#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define CADENCE_VALUE_SCALE 4
#define DEMAND_RESIDENCY_BONUS 4

// Two nibbles per byte: one stamp nibble and one state nibble per line.
// Total per-line metadata is exactly 32 KiB.
static uint8_t event_stamp[LLC_SETS * LLC_WAYS / 2];
static uint8_t line_state[LLC_SETS * LLC_WAYS / 2];

// State nibble: bits 0-1 = cadence state (0 unseen, 1 one event,
// 2 frequent cadence, 3 slower cadence); bit 2 = demand hit observed;
// bit 3 = cadence class confirmed by a repeated matching interval.
static uint64_t writeback_event_count;
static uint32_t tie_cursor;
static uint32_t pending_line;
static uint8_t pending_valid;

#define NIBBLE_GET(A, I) \
    ((uint8_t)(((A)[(I) >> 1] >> (((I) & 1U) * 4U)) & 0x0FU))
#define NIBBLE_SET(A, I, V) do { \
    uint32_t _i = (uint32_t)(I); \
    uint32_t _shift = (_i & 1U) * 4U; \
    uint8_t _mask = (uint8_t)(0x0FU << _shift); \
    (A)[_i >> 1] = (uint8_t)(((A)[_i >> 1] & (uint8_t)~_mask) | \
        (((uint8_t)(V) & 0x0FU) << _shift)); \
} while (0)

static uint32_t line_index(uint32_t set, uint32_t way)
{
    return set * LLC_WAYS + way;
}

static int32_t cadence_score(uint8_t state, uint32_t age)
{
    uint32_t cadence = state & 0x03U;
    if (cadence < 2U)
        return 0;

    // The learned classes distinguish short (up to four writeback hits)
    // and longer recurrence intervals. Protection fades after the forecast
    // interval has passed rather than persisting for the line's whole stay.
    uint32_t expected = (cadence == 2U) ? 3U : 10U;
    uint32_t confirmed = (state & 0x08U) ? 1U : 0U;
    int32_t raw;

    if (age <= expected) {
        raw = confirmed ? 4 : 2;
        raw += (int32_t)((age * 3U) / (expected + 1U));
    } else if (age <= expected + 2U) {
        raw = confirmed ? 2 : 0;
    } else {
        raw = 0;
    }

    return raw * CADENCE_VALUE_SCALE;
}

void InitReplacementState()
{
    cout << "Initialize Writeback-Cadence Forecast replacement state" << endl;

    for (uint32_t i = 0; i < LLC_SETS * LLC_WAYS / 2; i++) {
        event_stamp[i] = 0;
        line_state[i] = 0;
    }

    writeback_event_count = 0;
    tie_cursor = 0;
    pending_line = 0;
    pending_valid = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set, uint64_t PC, uint64_t paddr, uint32_t type)
{
    // An empty way always takes priority. This decision also consumes a
    // pending one-decision writeback shield, if there was one.
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        if (!current_set[way].valid) {
            pending_valid = 0;
            return way;
        }
    }

    uint32_t victim = 0;
    int32_t lowest_score = 0x7FFFFFFF;
    uint32_t start = tie_cursor & 0x0FU;

    for (uint32_t offset = 0; offset < LLC_WAYS; offset++) {
        uint32_t way = (start + offset) & 0x0FU;
        uint32_t index = line_index(set, way);
        uint8_t state = NIBBLE_GET(line_state, index);
        uint8_t stamp = NIBBLE_GET(event_stamp, index);
        uint32_t age = (uint32_t)(((uint8_t)writeback_event_count - stamp) & 0x0FU);

        int32_t score = cadence_score(state, age);
        if (state & 0x04U)
            score += DEMAND_RESIDENCY_BONUS;

        // A writeback hit shields that exact resident for the next victim
        // decision only; longer protection comes from repeated cadence.
        if (pending_valid && pending_line == index)
            score += 64;

        if (score < lowest_score) {
            lowest_score = score;
            victim = way;
        }
    }

    pending_valid = 0;
    tie_cursor = (tie_cursor + 1U) & 0x0FU;
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t victim_addr, uint32_t type, uint8_t hit)
{
    if (way >= LLC_WAYS)
        return;

    uint32_t index = line_index(set, way);
    uint8_t state = NIBBLE_GET(line_state, index);

    if (!hit) {
        // A fill begins a new residency. Only subsequent observed hits
        // establish demand persistence or writeback cadence.
        state = 0;
        NIBBLE_SET(line_state, index, state);
        NIBBLE_SET(event_stamp, index, (uint8_t)(writeback_event_count & 0x0FU));
        return;
    }

    if (type == LOAD || type == RFO)
        state |= 0x04U;

    if (type == WRITEBACK) {
        uint32_t old_class = state & 0x03U;
        uint8_t now = (uint8_t)((writeback_event_count + 1U) & 0x0FU);

        if (old_class == 0U) {
            // First event supplies the timestamp but no recurrence forecast.
            state = (uint8_t)((state & 0x0CU) | 0x01U);
        } else {
            uint8_t previous = NIBBLE_GET(event_stamp, index);
            uint32_t interval = (uint32_t)((now - previous) & 0x0FU);
            if (interval == 0U)
                interval = 16U;

            uint32_t new_class = (interval <= 4U) ? 2U : 3U;
            uint32_t old_learned_class = (old_class == 1U) ? 0U : old_class;
            uint8_t confirmed = (old_learned_class == new_class &&
                                 (state & 0x08U)) ? 1U : 0U;

            // A matching second interval confirms the forecast; a changed
            // interval replaces it and requires fresh repeated evidence.
            if (old_learned_class == new_class)
                confirmed = 1U;
            state = (uint8_t)((state & 0x04U) | new_class |
                              (confirmed ? 0x08U : 0U));
        }

        writeback_event_count++;
        NIBBLE_SET(event_stamp, index, (uint8_t)(writeback_event_count & 0x0FU));
        pending_line = index;
        pending_valid = 1;
    }

    NIBBLE_SET(line_state, index, state);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}