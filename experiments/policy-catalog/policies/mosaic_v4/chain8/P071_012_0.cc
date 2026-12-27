#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define FRESH_WB_GRACE_DECISIONS 1

// Two bits per line: 0 = no observed writeback, 1 = writeback with no
// subsequent demand return, 2 = demand returned after writeback, and
// 3 = freshly filled writeback (lifecycle category 1 plus one-decision grace).
static uint8_t line_state[LLC_SETS * LLC_WAYS / 4];
static uint8_t state_count[LLC_SETS][3];
static uint8_t tie_cursor[LLC_SETS];

static uint8_t pending_valid;
static uint8_t pending_empty;
static uint32_t pending_set;
static uint32_t pending_way;

#define STATE_GET(I) ((uint8_t)((line_state[(I) >> 2] >> (((I) & 3U) * 2U)) & 0x03U))
#define STATE_SET(I, V) do { \
    uint32_t _i = (uint32_t)(I); \
    uint32_t _shift = (_i & 3U) * 2U; \
    uint8_t _mask = (uint8_t)(0x03U << _shift); \
    line_state[_i >> 2] = (uint8_t)((line_state[_i >> 2] & (uint8_t)~_mask) | (((uint8_t)(V) & 0x03U) << _shift)); \
} while (0)

static uint32_t lifecycle_category(uint8_t raw_state)
{
    return raw_state == 3 ? 1U : (uint32_t)raw_state;
}

static void change_line_state(uint32_t set, uint32_t way, uint8_t new_state)
{
    uint32_t index = set * LLC_WAYS + way;
    uint8_t old_state = STATE_GET(index);
    uint32_t old_category = lifecycle_category(old_state);
    uint32_t new_category = lifecycle_category(new_state);

    if (old_category != new_category) {
        if (state_count[set][old_category] > 0)
            state_count[set][old_category]--;
        if (state_count[set][new_category] < LLC_WAYS)
            state_count[set][new_category]++;
    }
    STATE_SET(index, new_state);
}

void InitReplacementState()
{
    cout << "Initialize Settled-ownership redundancy exchange replacement state" << endl;

    for (uint32_t i = 0; i < LLC_SETS * LLC_WAYS / 4; i++)
        line_state[i] = 0;
    for (uint32_t set = 0; set < LLC_SETS; set++) {
        for (uint32_t category = 0; category < 3; category++)
            state_count[set][category] = 0;
        tie_cursor[set] = 0;
    }

    pending_valid = 0;
    pending_empty = 0;
    pending_set = 0;
    pending_way = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set, uint64_t PC, uint64_t paddr, uint32_t type)
{
    pending_valid = 1;
    pending_set = set;
    pending_empty = 0;

    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        if (!current_set[way].valid) {
            pending_way = way;
            pending_empty = 1;
            return way;
        }
    }

    uint8_t duplicate[3];
    for (uint32_t category = 0; category < 3; category++)
        duplicate[category] = (state_count[set][category] > 1) ? 1 : 0;

    // First preserve the portfolio rule: choose among lifecycle categories
    // represented by multiple ways. A non-fresh duplicate candidate is
    // preferred so a newly arrived writeback cannot be its immediate victim.
    uint8_t have_duplicate_nonfresh = 0;
    uint8_t have_any_nonfresh = 0;
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        uint32_t index = set * LLC_WAYS + way;
        uint8_t raw = STATE_GET(index);
        uint32_t category = lifecycle_category(raw);
        if (raw != 3) {
            have_any_nonfresh = 1;
            if (duplicate[category])
                have_duplicate_nonfresh = 1;
        }
    }

    // State priority: settled writeback/no-return first, then no observed
    // writeback, then a line that has demonstrated a demand return.
    uint32_t best_priority = 3;
    uint32_t victim = 0;
    uint32_t start = tie_cursor[set] & 0x0FU;

    for (uint32_t offset = 0; offset < LLC_WAYS; offset++) {
        uint32_t way = (start + offset) & 0x0FU;
        uint32_t index = set * LLC_WAYS + way;
        uint8_t raw = STATE_GET(index);
        uint32_t category = lifecycle_category(raw);
        uint8_t candidate = 0;

        if (have_duplicate_nonfresh) {
            candidate = duplicate[category] && raw != 3;
        } else if (have_any_nonfresh) {
            // If all duplicate candidates are fresh, protect them by using
            // another non-fresh resident rather than evicting a fresh fill.
            candidate = (raw != 3);
        } else {
            candidate = duplicate[category];
        }

        if (!candidate)
            continue;

        uint32_t priority = (category == 1) ? 0U : ((category == 0) ? 1U : 2U);
        if (priority < best_priority) {
            best_priority = priority;
            victim = way;
        }
    }

    // With 16 residents and only three lifecycle categories, a duplicate
    // category must exist. This fallback also keeps the return value valid
    // if metadata is ever inconsistent.
    if (best_priority == 3) {
        for (uint32_t offset = 0; offset < LLC_WAYS; offset++) {
            uint32_t way = (start + offset) & 0x0FU;
            uint8_t raw = STATE_GET(set * LLC_WAYS + way);
            uint32_t category = lifecycle_category(raw);
            uint32_t priority = (category == 1) ? 0U : ((category == 0) ? 1U : 2U);
            if (priority < best_priority) {
                best_priority = priority;
                victim = way;
            }
        }
    }

    pending_way = victim;
    tie_cursor[set] = (uint8_t)((tie_cursor[set] + 1U) & 0x0FU);

    // The grace lasts through this decision only. Fresh fills that were not
    // selected become ordinary settled-writeback residents afterward.
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        uint32_t index = set * LLC_WAYS + way;
        if (STATE_GET(index) == 3)
            STATE_SET(index, 1);
    }

    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t victim_addr, uint32_t type, uint8_t hit)
{
    if (way >= LLC_WAYS) {
        pending_valid = 0;
        return;
    }

    uint32_t index = set * LLC_WAYS + way;
    uint8_t raw = STATE_GET(index);

    if (hit) {
        if (type == WRITEBACK) {
            // A new writeback observation starts a fresh settled-ownership
            // interval, including when a prior interval had a demand return.
            change_line_state(set, way, 1);
        } else if (type == LOAD || type == RFO) {
            // Demand after a writeback is the positive lifecycle evidence.
            if (raw == 1 || raw == 3)
                change_line_state(set, way, 2);
        }
        pending_valid = 0;
        return;
    }

    // A replacement fill removes the previous resident's portfolio entry.
    // GetVictimInSet records whether the selected way was empty.
    if (pending_valid && pending_set == set && pending_way == way && !pending_empty) {
        uint32_t old_category = lifecycle_category(raw);
        if (state_count[set][old_category] > 0)
            state_count[set][old_category]--;
    }

    uint8_t new_state = (type == WRITEBACK) ? 3 : 0;
    uint32_t new_category = lifecycle_category(new_state);
    if (state_count[set][new_category] < LLC_WAYS)
        state_count[set][new_category]++;
    STATE_SET(index, new_state);
    pending_valid = 0;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}