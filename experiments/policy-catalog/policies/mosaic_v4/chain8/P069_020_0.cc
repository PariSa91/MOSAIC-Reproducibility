#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define REGRET_WEIGHT 4
#define WRITEBACK_GUARD 512

// Two six-byte contests per set: two 20-bit fingerprints, two one-bit
// features, and a valid bit. Remaining policy state is bit-packed.
static uint8_t contests[LLC_SETS][2][6];
static uint8_t demand_seen[(LLC_SETS * LLC_WAYS + 7) / 8];
static uint8_t writeback_guard[(LLC_SETS * 5 + 7) / 8];
static uint8_t contest_cursor[(LLC_SETS + 7) / 8];
static uint8_t tie_cursor[(LLC_SETS + 1) / 2];
// [return kind: non-WB/WB][evicted feature][retained feature], saturating 0..15.
static uint8_t regret_count[2][2][2];

static uint8_t pending_valid;
static uint32_t pending_set;
static uint8_t pending_slot;

static uint8_t get_bit(const uint8_t *array, uint32_t bit)
{
    return (uint8_t)((array[bit >> 3] >> (bit & 7U)) & 1U);
}

static void set_bit(uint8_t *array, uint32_t bit, uint8_t value)
{
    uint8_t mask = (uint8_t)(1U << (bit & 7U));
    if (value)
        array[bit >> 3] |= mask;
    else
        array[bit >> 3] &= (uint8_t)~mask;
}

static uint8_t get_five_bits(const uint8_t *array, uint32_t item)
{
    uint32_t bit = item * 5U;
    uint32_t byte = bit >> 3;
    uint32_t shift = bit & 7U;
    uint16_t value = array[byte];
    if (shift + 5U > 8U)
        value |= (uint16_t)array[byte + 1U] << 8;
    return (uint8_t)((value >> shift) & 0x1FU);
}

static void set_five_bits(uint8_t *array, uint32_t item, uint8_t value)
{
    uint32_t bit = item * 5U;
    uint32_t byte = bit >> 3;
    uint32_t shift = bit & 7U;
    uint16_t current = array[byte];
    if (shift + 5U > 8U)
        current |= (uint16_t)array[byte + 1U] << 8;
    uint16_t mask = (uint16_t)(0x1FU << shift);
    current = (uint16_t)((current & (uint16_t)~mask) |
                         (((uint16_t)value & 0x1FU) << shift));
    array[byte] = (uint8_t)current;
    if (shift + 5U > 8U)
        array[byte + 1U] = (uint8_t)(current >> 8);
}

static uint8_t get_tie_cursor(uint32_t set)
{
    uint8_t packed = tie_cursor[set >> 1];
    return (uint8_t)((packed >> ((set & 1U) * 4U)) & 0x0FU);
}

static void set_tie_cursor(uint32_t set, uint8_t value)
{
    uint32_t shift = (set & 1U) * 4U;
    uint8_t mask = (uint8_t)(0x0FU << shift);
    tie_cursor[set >> 1] = (uint8_t)((tie_cursor[set >> 1] & (uint8_t)~mask) |
                                     ((value & 0x0FU) << shift));
}

static uint64_t line_fingerprint(uint64_t line_address)
{
    // Mix the line address before retaining 20 bits; zero is reserved as invalid.
    uint64_t x = line_address + 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x ^= x >> 31;
    uint64_t fingerprint = x & 0xFFFFFULL;
    return fingerprint ? fingerprint : 1ULL;
}

static uint32_t read_u24(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16);
}

static void clear_contest(uint32_t set, uint32_t slot)
{
    for (uint32_t i = 0; i < 6; i++)
        contests[set][slot][i] = 0;
}

static uint8_t contest_is_valid(uint32_t set, uint32_t slot)
{
    return (uint8_t)((read_u24(&contests[set][slot][3]) & 0x400000U) != 0);
}

static void store_contest(uint32_t set, uint32_t slot, uint64_t selected_fp,
                          uint64_t runner_fp, uint8_t selected_feature,
                          uint8_t runner_feature)
{
    uint32_t selected = (uint32_t)(selected_fp & 0xFFFFFU);
    uint32_t runner = (uint32_t)(runner_fp & 0xFFFFFU);
    contests[set][slot][0] = (uint8_t)selected;
    contests[set][slot][1] = (uint8_t)(selected >> 8);
    contests[set][slot][2] = (uint8_t)(selected >> 16);

    uint32_t packed = runner | ((uint32_t)(selected_feature & 1U) << 20) |
                      ((uint32_t)(runner_feature & 1U) << 21) | 0x400000U;
    contests[set][slot][3] = (uint8_t)packed;
    contests[set][slot][4] = (uint8_t)(packed >> 8);
    contests[set][slot][5] = (uint8_t)(packed >> 16);
}

static void decay_regret_counts(void)
{
    for (uint32_t kind = 0; kind < 2; kind++)
        for (uint32_t evicted = 0; evicted < 2; evicted++)
            for (uint32_t retained = 0; retained < 2; retained++)
                regret_count[kind][evicted][retained] >>= 1;
}

static void record_regret(uint32_t kind, uint8_t evicted_feature,
                          uint8_t retained_feature)
{
    uint8_t *counter = &regret_count[kind][evicted_feature & 1U][retained_feature & 1U];
    if (*counter >= 15)
        decay_regret_counts();
    counter = &regret_count[kind][evicted_feature & 1U][retained_feature & 1U];
    if (*counter < 15)
        (*counter)++;
}

static void resolve_contests(uint32_t set, uint64_t fingerprint,
                             uint32_t type, uint8_t skip_slot)
{
    uint32_t kind = (type == WRITEBACK) ? 1U : 0U;
    for (uint32_t slot = 0; slot < 2; slot++) {
        if (skip_slot && slot == pending_slot)
            continue;
        if (!contest_is_valid(set, slot))
            continue;

        uint32_t selected_fp = read_u24(&contests[set][slot][0]) & 0xFFFFFU;
        uint32_t packed = read_u24(&contests[set][slot][3]);
        uint32_t runner_fp = packed & 0xFFFFFU;
        uint8_t selected_feature = (uint8_t)((packed >> 20) & 1U);
        uint8_t runner_feature = (uint8_t)((packed >> 21) & 1U);

        if ((uint32_t)fingerprint == selected_fp) {
            // Returning to the discarded choice indicates that its eviction
            // had opportunity cost.
            record_regret(kind, selected_feature, runner_feature);
            clear_contest(set, slot);
        } else if ((uint32_t)fingerprint == runner_fp) {
            // The retained alternative returned first, supporting the choice.
            record_regret(kind, runner_feature, selected_feature);
            clear_contest(set, slot);
        }
    }
}

static int32_t feature_regret_score(uint8_t feature)
{
    uint8_t other = (uint8_t)(feature ^ 1U);
    int32_t evicting_cost = (int32_t)regret_count[0][feature][other] +
                            (int32_t)regret_count[1][feature][other];
    int32_t other_cost = (int32_t)regret_count[0][other][feature] +
                         (int32_t)regret_count[1][other][feature];
    return REGRET_WEIGHT * (evicting_cost - other_cost);
}

void InitReplacementState()
{
    cout << "Initialize Delayed Displacement Regret replacement state" << endl;

    for (uint32_t set = 0; set < LLC_SETS; set++) {
        for (uint32_t slot = 0; slot < 2; slot++)
            clear_contest(set, slot);
        set_five_bits(writeback_guard, set, 0);
        set_bit(contest_cursor, set, 0);
        set_tie_cursor(set, 0);
    }
    for (uint32_t i = 0; i < (LLC_SETS * LLC_WAYS + 7) / 8; i++)
        demand_seen[i] = 0;
    for (uint32_t kind = 0; kind < 2; kind++)
        for (uint32_t evicted = 0; evicted < 2; evicted++)
            for (uint32_t retained = 0; retained < 2; retained++)
                regret_count[kind][evicted][retained] = 0;

    pending_valid = 0;
    pending_set = 0;
    pending_slot = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    pending_valid = 0;
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        if (!current_set[way].valid)
            return way;
    }

    uint8_t guard_code = get_five_bits(writeback_guard, set);
    uint32_t guarded_way = (guard_code > 0) ? (uint32_t)(guard_code - 1U) : LLC_WAYS;
    uint32_t start = get_tie_cursor(set);
    uint32_t victim = 0;
    uint32_t runner = 1;
    int32_t best_score = 0x7FFFFFFF;
    int32_t second_score = 0x7FFFFFFF;
    uint8_t victim_feature = 0;
    uint8_t runner_feature = 0;

    for (uint32_t offset = 0; offset < LLC_WAYS; offset++) {
        uint32_t way = (start + offset) & 0x0FU;
        uint32_t line_index = set * LLC_WAYS + way;
        uint8_t feature = get_bit(demand_seen, line_index);
        int32_t score = feature_regret_score(feature);
        if (way == guarded_way)
            score += WRITEBACK_GUARD;

        if (score < best_score) {
            runner = victim;
            second_score = best_score;
            runner_feature = victim_feature;
            victim = way;
            best_score = score;
            victim_feature = feature;
        } else if (score < second_score) {
            runner = way;
            second_score = score;
            runner_feature = feature;
        }
    }

    uint64_t requested_fp = line_fingerprint(paddr >> 6);
    uint64_t selected_fp = line_fingerprint(current_set[victim].full_addr >> 6);
    uint64_t runner_fp = line_fingerprint(current_set[runner].full_addr >> 6);

    uint8_t slot = get_bit(contest_cursor, set);
    store_contest(set, slot, selected_fp, runner_fp, victim_feature, runner_feature);
    set_bit(contest_cursor, set, (uint8_t)(slot ^ 1U));

    // Consume this set's one-decision writeback protection only when a
    // full-set victim decision is made.
    set_five_bits(writeback_guard, set, 0);
    set_tie_cursor(set, (uint8_t)((start + 1U) & 0x0FU));

    // The request is a miss, so it should match neither resident candidate;
    // the explicit check also avoids learning from a rare fingerprint alias.
    pending_valid = 1;
    pending_set = set;
    pending_slot = slot;
    if (selected_fp == requested_fp || runner_fp == requested_fp)
        pending_valid = 0;

    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    if (way >= LLC_WAYS) {
        pending_valid = 0;
        return;
    }

    uint8_t skip_new_contest = (uint8_t)(pending_valid && pending_set == set && !hit);
    resolve_contests(set, line_fingerprint(paddr >> 6), type, skip_new_contest);
    pending_valid = 0;

    uint32_t line_index = set * LLC_WAYS + way;
    if (!hit) {
        // A newly installed line has not yet demonstrated demand reuse.
        set_bit(demand_seen, line_index, 0);
    } else if (type == LOAD || type == RFO) {
        set_bit(demand_seen, line_index, 1);
    }

    if (type == WRITEBACK)
        set_five_bits(writeback_guard, set, (uint8_t)(way + 1U));
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}