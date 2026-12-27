// ===== MOSAIC V3 guard (set dueling against LRU, Qureshi et al. ISCA 2007) =====
// The searched policy below is compiled under renamed entry points. About 64 leader sets (1/32, chosen by a hash of the set index)
// always follow it, about 64 always follow LRU; a 12-bit saturating selector counts their miss difference and the other sets
// switch to the leader group that leads by a net 256 misses (hysteresis), starting with LRU. The searched policy sees every
// access in every set, so its predictors keep training; LRU state is kept for every set.
#define InitReplacementState mosaic_inner_Init
#define GetVictimInSet mosaic_inner_Victim
#define UpdateReplacementState mosaic_inner_Update
#define PrintStats_Heartbeat mosaic_inner_HB
#define PrintStats mosaic_inner_PS
// ----- searched policy -----
#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define COHORT_WEIGHT 2
#define PAIR_WEIGHT 2
#define CONVERTED_LINE_BONUS 5
#define FRESH_WB_BONUS 12
#define MIN_EXPOSURE_RANK 2
#define COHORT_SCALE 12

// Per line: 4-bit context/use/writeback state and a 2-bit recency rank.
// One 28-bit delayed contest per set stores two 12-bit fingerprints and
// their 2-bit insertion contexts. Total policy arrays use 31 KiB.
static uint8_t line_meta[LLC_SETS * LLC_WAYS / 2];
static uint8_t recency_rank[LLC_SETS * LLC_WAYS / 4];
static uint8_t contest_bits[LLC_SETS * 7 / 2];

static uint8_t cohort_success[4];
static uint8_t cohort_trials[4];
static uint8_t pair_bad[2][4][4];
static uint8_t pair_good[2][4][4];

static uint64_t previous_demand_line;
static uint8_t have_previous_demand;
static uint8_t current_context;
static uint32_t tie_cursor;
static uint8_t pending_valid;
static uint8_t pending_empty;
static uint32_t pending_set;
static uint32_t pending_way;

#define NIBBLE_GET(A, I) ((uint8_t)(((A)[(I) >> 1] >> (((I) & 1U) * 4U)) & 0x0FU))
#define NIBBLE_SET(A, I, V) do { \
    uint32_t _i = (uint32_t)(I); \
    uint32_t _s = (_i & 1U) * 4U; \
    uint8_t _m = (uint8_t)(0x0FU << _s); \
    (A)[_i >> 1] = (uint8_t)(((A)[_i >> 1] & (uint8_t)~_m) | (((uint8_t)(V) & 0x0FU) << _s)); \
} while (0)

static uint8_t rank_get(uint32_t index)
{
    uint32_t shift = (index & 3U) * 2U;
    return (uint8_t)((recency_rank[index >> 2] >> shift) & 0x03U);
}

static void rank_set(uint32_t index, uint8_t value)
{
    uint32_t shift = (index & 3U) * 2U;
    uint8_t mask = (uint8_t)(0x03U << shift);
    recency_rank[index >> 2] = (uint8_t)((recency_rank[index >> 2] & (uint8_t)~mask) |
                                         ((value & 0x03U) << shift));
}

static uint32_t read_contest(uint32_t set)
{
    uint32_t bit_offset = set * 28U;
    uint32_t value = 0;
    for (uint32_t bit = 0; bit < 28U; bit++) {
        uint32_t pos = bit_offset + bit;
        value |= (uint32_t)((contest_bits[pos >> 3] >> (pos & 7U)) & 1U) << bit;
    }
    return value;
}

static void write_contest(uint32_t set, uint32_t value)
{
    uint32_t bit_offset = set * 28U;
    for (uint32_t bit = 0; bit < 28U; bit++) {
        uint32_t pos = bit_offset + bit;
        uint8_t mask = (uint8_t)(1U << (pos & 7U));
        if ((value >> bit) & 1U)
            contest_bits[pos >> 3] |= mask;
        else
            contest_bits[pos >> 3] &= (uint8_t)~mask;
    }
}

static uint16_t line_fingerprint(uint64_t line_address)
{
    uint64_t x = line_address + 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x ^= x >> 31;
    uint16_t fp = (uint16_t)(x & 0x0FFFU);
    return fp ? fp : 1U;
}

static void record_cohort_outcome(uint32_t context, uint8_t success)
{
    if (cohort_trials[context] >= 63U) {
        cohort_trials[context] >>= 1;
        cohort_success[context] >>= 1;
    }
    cohort_trials[context]++;
    if (success && cohort_success[context] < 63U)
        cohort_success[context]++;
}

static int32_t cohort_yield_score(uint32_t context)
{
    int32_t centered = 2 * (int32_t)cohort_success[context] - (int32_t)cohort_trials[context];
    return (centered * COHORT_SCALE) / ((int32_t)cohort_trials[context] + 4);
}

static void record_pair_outcome(uint32_t kind, uint32_t selected_context,
                                uint32_t runner_context, uint8_t selected_returned)
{
    if (selected_context == runner_context)
        return;

    uint8_t *counter = selected_returned
        ? &pair_bad[kind][selected_context][runner_context]
        : &pair_good[kind][selected_context][runner_context];

    if (*counter >= 31U) {
        for (uint32_t k = 0; k < 2; k++)
            for (uint32_t a = 0; a < 4; a++)
                for (uint32_t b = 0; b < 4; b++) {
                    pair_bad[k][a][b] >>= 1;
                    pair_good[k][a][b] >>= 1;
                }
        counter = selected_returned
            ? &pair_bad[kind][selected_context][runner_context]
            : &pair_good[kind][selected_context][runner_context];
    }
    if (*counter < 31U)
        (*counter)++;
}

static int32_t pair_tournament_score(uint32_t context)
{
    int32_t score = 0;
    for (uint32_t other = 0; other < 4; other++) {
        if (other == context)
            continue;
        uint32_t bad = (uint32_t)pair_bad[0][context][other] + pair_bad[1][context][other];
        uint32_t good = (uint32_t)pair_good[0][context][other] + pair_good[1][context][other];
        score += ((int32_t)bad - (int32_t)good) * 4 / ((int32_t)bad + (int32_t)good + 1);
    }
    return score;
}

static void resolve_contest(uint32_t set, uint16_t fingerprint, uint32_t type)
{
    uint32_t packed = read_contest(set);
    uint16_t selected_fp = (uint16_t)(packed & 0x0FFFU);
    if (selected_fp == 0)
        return;

    uint32_t selected_context = (packed >> 12) & 0x03U;
    uint16_t runner_fp = (uint16_t)((packed >> 14) & 0x0FFFU);
    uint32_t runner_context = (packed >> 26) & 0x03U;
    uint32_t kind = (type == WRITEBACK) ? 1U : 0U;

    if (fingerprint == selected_fp) {
        record_pair_outcome(kind, selected_context, runner_context, 1);
        write_contest(set, 0);
    } else if (fingerprint == runner_fp) {
        record_pair_outcome(kind, selected_context, runner_context, 0);
        write_contest(set, 0);
    }
}

static void update_recency(uint32_t set, uint32_t way)
{
    uint32_t index = set * LLC_WAYS + way;
    uint8_t old_rank = rank_get(index);
    for (uint32_t other = 0; other < LLC_WAYS; other++) {
        if (other == way)
            continue;
        uint32_t other_index = set * LLC_WAYS + other;
        uint8_t rank = rank_get(other_index);
        if (rank < old_rank && rank < 3U)
            rank_set(other_index, (uint8_t)(rank + 1U));
    }
    rank_set(index, 0);
}

void InitReplacementState()
{
    cout << "Initialize Cohort Displacement Tournament replacement state" << endl;

    for (uint32_t i = 0; i < LLC_SETS * LLC_WAYS / 2; i++)
        line_meta[i] = 0;
    for (uint32_t i = 0; i < LLC_SETS * LLC_WAYS / 4; i++)
        recency_rank[i] = 0xFFU;
    for (uint32_t i = 0; i < LLC_SETS * 7 / 2; i++)
        contest_bits[i] = 0;
    for (uint32_t i = 0; i < 4; i++) {
        cohort_success[i] = 0;
        cohort_trials[i] = 0;
    }
    for (uint32_t k = 0; k < 2; k++)
        for (uint32_t a = 0; a < 4; a++)
            for (uint32_t b = 0; b < 4; b++) {
                pair_bad[k][a][b] = 0;
                pair_good[k][a][b] = 0;
            }

    previous_demand_line = 0;
    have_previous_demand = 0;
    current_context = 0;
    tie_cursor = 0;
    pending_valid = 0;
    pending_empty = 0;
    pending_set = 0;
    pending_way = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    pending_valid = 0;
    uint16_t requested_fp = line_fingerprint(paddr >> 6);
    resolve_contest(set, requested_fp, type);

    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        if (!current_set[way].valid) {
            pending_valid = 1;
            pending_empty = 1;
            pending_set = set;
            pending_way = way;
            return way;
        }
    }

    uint32_t start = tie_cursor & 0x0FU;
    uint32_t victim = start;
    uint32_t runner = (start + 1U) & 0x0FU;
    int32_t best_score = 0x7FFFFFFF;
    int32_t second_score = 0x7FFFFFFF;
    uint32_t victim_context = 0;
    uint32_t runner_context = 0;

    for (uint32_t offset = 0; offset < LLC_WAYS; offset++) {
        uint32_t way = (start + offset) & 0x0FU;
        uint32_t index = set * LLC_WAYS + way;
        uint8_t meta = NIBBLE_GET(line_meta, index);
        uint32_t context = meta & 0x03U;
        uint32_t rank = rank_get(index);
        int32_t score = COHORT_WEIGHT * cohort_yield_score(context);
        score += PAIR_WEIGHT * pair_tournament_score(context);
        score += (int32_t)(3U - rank) * 2;

        if ((meta & 0x0CU) == 0x08U)
            score += FRESH_WB_BONUS;
        else if ((meta & 0x0CU) == 0x0CU)
            score += CONVERTED_LINE_BONUS;

        if (score < best_score) {
            second_score = best_score;
            runner = victim;
            runner_context = victim_context;
            best_score = score;
            victim = way;
            victim_context = context;
        } else if (score < second_score) {
            second_score = score;
            runner = way;
            runner_context = context;
        }
    }

    uint64_t selected_line = current_set[victim].full_addr >> 6;
    uint64_t runner_line = current_set[runner].full_addr >> 6;
    uint16_t selected_fp = line_fingerprint(selected_line);
    uint16_t runner_fp = line_fingerprint(runner_line);
    if (selected_fp != runner_fp) {
        uint32_t packed = (uint32_t)selected_fp |
                          (victim_context << 12) |
                          ((uint32_t)runner_fp << 14) |
                          (runner_context << 26);
        write_contest(set, packed);
    } else {
        write_contest(set, 0);
    }

    // Fresh writeback grace lasts one full-set decision; converted lines keep
    // their persistent state. Demand-used/writeback-associated lines retain W.
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        uint32_t index = set * LLC_WAYS + way;
        uint8_t meta = NIBBLE_GET(line_meta, index);
        if ((meta & 0x0CU) == 0x08U)
            NIBBLE_SET(line_meta, index, meta & 0x07U);
    }

    tie_cursor++;
    pending_valid = 1;
    pending_empty = 0;
    pending_set = set;
    pending_way = victim;
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                             uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                             uint32_t type, uint8_t hit)
{
    uint8_t demand_access = (type == LOAD || type == RFO);
    if (demand_access) {
        uint64_t line_address = paddr >> 6;
        if (!have_previous_demand) {
            current_context = 0;
            have_previous_demand = 1;
        } else {
            uint64_t distance = (line_address >= previous_demand_line)
                              ? line_address - previous_demand_line
                              : previous_demand_line - line_address;
            if (distance == 0)
                current_context = 0;
            else if (distance <= 4)
                current_context = 1;
            else if (distance <= 32)
                current_context = 2;
            else
                current_context = 3;
        }
        previous_demand_line = line_address;
    }

    if (way >= LLC_WAYS) {
        pending_valid = 0;
        return;
    }

    // The fill's contest was installed by GetVictimInSet; later hits and
    // fills resolve the outstanding selected-versus-runner comparison.
    if (hit || !pending_valid || pending_set != set)
        resolve_contest(set, line_fingerprint(paddr >> 6), type);

    uint32_t index = set * LLC_WAYS + way;
    uint8_t meta = NIBBLE_GET(line_meta, index);

    if (!hit) {
        uint8_t was_empty = (uint8_t)(pending_valid && pending_set == set &&
                                      pending_way == way && pending_empty);
        if (!was_empty) {
            uint32_t old_context = meta & 0x03U;
            uint8_t reused = (uint8_t)((meta & 0x04U) != 0);
            if (reused)
                record_cohort_outcome(old_context, 1);
            else if (rank_get(index) >= MIN_EXPOSURE_RANK)
                record_cohort_outcome(old_context, 0);
        }

        uint8_t new_meta = (uint8_t)(current_context & 0x03U);
        if (type == WRITEBACK)
            new_meta |= 0x08U;
        NIBBLE_SET(line_meta, index, new_meta);
    } else {
        if (demand_access)
            meta |= 0x04U;
        if (type == WRITEBACK)
            meta |= 0x08U;
        NIBBLE_SET(line_meta, index, meta);
    }

    update_recency(set, way);
    pending_valid = 0;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}
// ----- end of searched policy -----
#undef InitReplacementState
#undef GetVictimInSet
#undef UpdateReplacementState
#undef PrintStats_Heartbeat
#undef PrintStats
void InitReplacementState();
uint32_t GetVictimInSet(uint32_t, uint32_t, const BLOCK *, uint64_t, uint64_t, uint32_t);
void UpdateReplacementState(uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint64_t, uint32_t, uint8_t);
void PrintStats_Heartbeat();
void PrintStats();
static uint8_t mosaic_g_lru[2048][16];
static int mosaic_g_psel = 2048;        // 12-bit selector (0..4095), starts at the midpoint
static bool mosaic_g_mode = false;      // follower mode: false = LRU, true = searched policy (start: LRU)
// leader sets chosen by a multiplicative hash of the set index: about 64 policy leaders and 64 LRU leaders
static uint8_t mosaic_g_role(uint32_t s) { uint32_t h = (s * 2654435761u) >> 26; return h < 2 ? 1 : (h < 4 ? 2 : 0); } // 1: policy leader, 2: LRU leader
static bool mosaic_g_use_pol(uint32_t s) { uint8_t r = mosaic_g_role(s); return r == 1 || (r == 0 && mosaic_g_mode); }
void InitReplacementState() { for (int i = 0; i < 2048; i++) for (int j = 0; j < 16; j++) mosaic_g_lru[i][j] = j; mosaic_inner_Init(); }
uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *cs, uint64_t PC, uint64_t paddr, uint32_t type) {
    uint32_t v = mosaic_inner_Victim(cpu, set, cs, PC, paddr, type);
    uint8_t r = mosaic_g_role(set);
    if (r == 1 && mosaic_g_psel < 4095) mosaic_g_psel++;   // miss in a policy leader set: towards LRU
    if (r == 2 && mosaic_g_psel > 0) mosaic_g_psel--;      // miss in an LRU leader set: towards the policy
    // hysteresis: followers switch only after a net 256-miss advantage of one leader group, because every mode switch costs hits
    if (mosaic_g_psel <= 2048 - 256) mosaic_g_mode = true; else if (mosaic_g_psel >= 2048 + 256) mosaic_g_mode = false;
    if (mosaic_g_use_pol(set)) return v;
    for (uint32_t w = 0; w < 16; w++) if (!cs[w].valid) return w;
    for (uint32_t w = 0; w < 16; w++) if (mosaic_g_lru[set][w] == 15) return w;
    return 0;
}
void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t va, uint32_t type, uint8_t hit) {
    if (way < 16) { uint8_t o = mosaic_g_lru[set][way]; for (int i = 0; i < 16; i++) if (mosaic_g_lru[set][i] < o) mosaic_g_lru[set][i]++; mosaic_g_lru[set][way] = 0; }
    mosaic_inner_Update(cpu, set, way, paddr, PC, va, type, hit);
}
void PrintStats_Heartbeat() { mosaic_inner_HB(); }
void PrintStats() { mosaic_inner_PS(); }
