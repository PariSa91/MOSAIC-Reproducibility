#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define PREF_SATURATION 30
#define HIT_EVIDENCE_MAX 6
#define DEMAND_RANK_WEIGHT 16
#define CONVERSION_WEIGHT 12
#define WRITEBACK_ONLY_PENALTY 10
#define DECAY_INTERVAL 256

// Six bits per resident line, packed as 96 bits per set: demand rank (2),
// writeback-seen (1), conversion grade (2), and unresolved handoff (1).
// Total resident state is 24 KiB.
static uint32_t line_state[LLC_SETS][3];
static uint8_t tie_cursor[LLC_SETS];
static int8_t preference[8][8];
static uint8_t demand_hit_evidence[8];
static uint32_t demand_event_clock;

static uint32_t get_history(uint32_t set, uint32_t way)
{
    const uint32_t first_bit = way * 6;
    uint32_t value = 0;
    for (uint32_t bit = 0; bit < 6; ++bit) {
        const uint32_t position = first_bit + bit;
        const uint32_t word = position >> 5;
        const uint32_t offset = position & 31u;
        value |= ((line_state[set][word] >> offset) & 1u) << bit;
    }
    return value;
}

static void set_history(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t first_bit = way * 6;
    for (uint32_t bit = 0; bit < 6; ++bit) {
        const uint32_t position = first_bit + bit;
        const uint32_t word = position >> 5;
        const uint32_t offset = position & 31u;
        const uint32_t mask = 1u << offset;
        if ((value & (1u << bit)) != 0)
            line_state[set][word] |= mask;
        else
            line_state[set][word] &= ~mask;
    }
}

static uint32_t history_class(uint32_t history)
{
    return (history & 3u) | ((history & 4u) ? 4u : 0u);
}

static void advance_demand_epoch()
{
    ++demand_event_clock;
    if ((demand_event_clock % DECAY_INTERVAL) != 0)
        return;

    for (uint32_t a = 0; a < 8; ++a) {
        if (demand_hit_evidence[a] != 0)
            --demand_hit_evidence[a];
        for (uint32_t b = 0; b < 8; ++b) {
            if (preference[a][b] > 0)
                --preference[a][b];
            else if (preference[a][b] < 0)
                ++preference[a][b];
        }
    }
}

static void update_preference(uint32_t winner, uint32_t other)
{
    if (winner >= 8 || other >= 8 || winner == other)
        return;

    int value = static_cast<int>(preference[winner][other]) + 1;
    if (value > PREF_SATURATION)
        value = PREF_SATURATION;
    preference[winner][other] = static_cast<int8_t>(value);

    value = static_cast<int>(preference[other][winner]) - 1;
    if (value < -PREF_SATURATION)
        value = -PREF_SATURATION;
    preference[other][winner] = static_cast<int8_t>(value);
}

static void record_demand_hit(uint32_t set, uint32_t way, uint32_t hit_class)
{
    if (demand_hit_evidence[hit_class] < HIT_EVIDENCE_MAX)
        ++demand_hit_evidence[hit_class];

    // Each competing class votes once per successful demand hit, regardless
    // of how many ways of that class currently occupy the set.
    uint8_t competitors = 0;
    for (uint32_t other_way = 0; other_way < LLC_WAYS; ++other_way) {
        if (other_way == way)
            continue;
        const uint32_t other_class = history_class(get_history(set, other_way));
        competitors |= static_cast<uint8_t>(1u << other_class);
    }
    for (uint32_t other_class = 0; other_class < 8; ++other_class) {
        if ((competitors & (1u << other_class)) != 0)
            update_preference(hit_class, other_class);
    }
}

static int32_t victim_value(uint32_t history)
{
    const uint32_t cls = history_class(history);
    int32_t pairwise = 0;
    for (uint32_t other = 0; other < 8; ++other)
        pairwise += static_cast<int32_t>(preference[cls][other]);

    const uint32_t rank = history & 3u;
    const uint32_t conversion = (history >> 3) & 3u;
    int32_t value = pairwise * (HIT_EVIDENCE_MAX + 1);
    value += static_cast<int32_t>(demand_hit_evidence[cls]);
    value += static_cast<int32_t>(rank) * DEMAND_RANK_WEIGHT;
    value += static_cast<int32_t>(conversion) * CONVERSION_WEIGHT;

    // A writeback-observed line with no demand recurrence or conversion has
    // weak evidence of demand value; this is a modest penalty, not a bypass.
    if ((history & 4u) != 0 && rank == 0 && conversion == 0)
        value -= WRITEBACK_ONLY_PENALTY;
    return value;
}

void InitReplacementState()
{
    cout << "Initialize Resident Handoff-Conversion Tournament replacement state" << endl;

    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t word = 0; word < 3; ++word)
            line_state[set][word] = 0;
        tie_cursor[set] = 0;
    }

    for (uint32_t a = 0; a < 8; ++a) {
        demand_hit_evidence[a] = 0;
        for (uint32_t b = 0; b < 8; ++b)
            preference[a][b] = 0;
    }
    demand_event_clock = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    if (set >= LLC_SETS)
        return 0;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const uint32_t start = tie_cursor[set] & (LLC_WAYS - 1);
    tie_cursor[set] = static_cast<uint8_t>((tie_cursor[set] + 1) & (LLC_WAYS - 1));

    uint32_t victim = start;
    int32_t lowest = victim_value(get_history(set, start));
    for (uint32_t offset = 1; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        const int32_t value = victim_value(get_history(set, way));
        if (value < lowest) {
            lowest = value;
            victim = way;
        }
    }
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;
    (void)PC;
    (void)victim_addr;

    // This policy never bypasses; defensively ignore a bypass notification.
    if (set >= LLC_SETS || way >= LLC_WAYS)
        return;

    const bool demand = (type == LOAD || type == RFO);
    if (demand)
        advance_demand_epoch();

    uint32_t history = get_history(set, way);

    if (hit) {
        if (demand) {
            const uint32_t old_class = history_class(history);
            record_demand_hit(set, way, old_class);

            uint32_t rank = history & 3u;
            if (rank < 3u)
                ++rank;
            history = (history & ~3u) | rank;

            uint32_t conversion = (history >> 3) & 3u;
            if ((history & (1u << 5)) != 0) {
                if (conversion < 3u)
                    ++conversion;
                history &= ~(1u << 5); // consume the observed handoff
            } else if (conversion != 0) {
                --conversion;
            }
            history = (history & ~(3u << 3)) | (conversion << 3);
        } else if (type == WRITEBACK) {
            history |= (1u << 2) | (1u << 5);
        }
        set_history(set, way, history);
        return;
    }

    // A fill starts fresh resident history. A writeback fill records a
    // handoff; only a later resident demand hit can establish conversion.
    uint32_t new_history = 0;
    if (demand)
        new_history = 1u;
    else if (type == WRITEBACK)
        new_history = (1u << 2) | (1u << 5);
    set_history(set, way, new_history);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}