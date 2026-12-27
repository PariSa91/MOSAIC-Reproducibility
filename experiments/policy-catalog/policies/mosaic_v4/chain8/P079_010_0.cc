#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define PAIR_WEIGHT 2
#define MIN_AGE_FOR_CENSOR 4

// Exactly 8 bits per line: a metadata nibble and an age/valid nibble.
static uint8_t line_meta[LLC_SETS * LLC_WAYS / 2];
static uint8_t age_valid[LLC_SETS * LLC_WAYS / 2];

// Shared cohort survival estimates and pairwise hit-competition estimates.
static int8_t cohort_utility[4];
static int8_t pairwise_utility[4][4];

static uint64_t previous_demand_line;
static uint8_t have_previous_demand;
static uint8_t current_context;
static uint32_t tie_cursor;
static uint32_t pending_set;
static uint32_t pending_way;
static uint8_t pending_valid;
static uint8_t pending_empty;

#define NIBBLE_GET(A, I) ((uint8_t)(((A)[(I) >> 1] >> (((I) & 1U) * 4U)) & 0x0FU))
#define NIBBLE_SET(A, I, V) do { \
    uint32_t _i = (uint32_t)(I); \
    uint32_t _s = (_i & 1U) * 4U; \
    uint8_t _m = (uint8_t)(0x0FU << _s); \
    (A)[_i >> 1] = (uint8_t)(((A)[_i >> 1] & (uint8_t)~_m) | (((uint8_t)(V) & 0x0FU) << _s)); \
} while (0)

static int8_t clamp_cohort(int32_t value)
{
    if (value > 15) value = 15;
    if (value < -15) value = -15;
    return (int8_t)value;
}

static int8_t clamp_pairwise(int32_t value)
{
    if (value > 31) value = 31;
    if (value < -31) value = -31;
    return (int8_t)value;
}

static uint8_t classify_demand_line(uint64_t line_address)
{
    uint8_t context = 0;
    if (have_previous_demand) {
        uint64_t distance = (line_address >= previous_demand_line)
                         ? line_address - previous_demand_line
                         : previous_demand_line - line_address;
        if (distance == 0)
            context = 0;
        else if (distance <= 4)
            context = 1;
        else if (distance <= 32)
            context = 2;
        else
            context = 3;
    }
    previous_demand_line = line_address;
    have_previous_demand = 1;
    current_context = context;
    return context;
}

void InitReplacementState()
{
    cout << "Initialize Cohort Competition with Censored Survival replacement state" << endl;
    for (uint32_t i = 0; i < LLC_SETS * LLC_WAYS / 2; i++) {
        line_meta[i] = 0;
        age_valid[i] = 0;
    }
    for (uint32_t i = 0; i < 4; i++) {
        cohort_utility[i] = 0;
        for (uint32_t j = 0; j < 4; j++)
            pairwise_utility[i][j] = 0;
    }
    previous_demand_line = 0;
    have_previous_demand = 0;
    current_context = 0;
    tie_cursor = 0;
    pending_set = 0;
    pending_way = 0;
    pending_valid = 0;
    pending_empty = 0;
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

    uint32_t victim = 0;
    int32_t lowest_score = 0x7FFFFFFF;
    uint32_t start = tie_cursor & 0x0FU;

    for (uint32_t offset = 0; offset < LLC_WAYS; offset++) {
        uint32_t way = (start + offset) & 0x0FU;
        uint32_t index = set * LLC_WAYS + way;
        uint8_t meta = NIBBLE_GET(line_meta, index);
        uint8_t av = NIBBLE_GET(age_valid, index);
        uint32_t context = meta & 0x03U;
        uint32_t age = av & 0x07U;

        // Compare this cohort with the distinct cohorts currently competing
        // for residency in this set. Pairwise values are learned from hits.
        int32_t competition = 0;
        int32_t opponents = 0;
        for (uint32_t other = 0; other < LLC_WAYS; other++) {
            if (other == way)
                continue;
            uint32_t other_index = set * LLC_WAYS + other;
            uint8_t other_av = NIBBLE_GET(age_valid, other_index);
            if (!(other_av & 0x08U))
                continue;
            uint32_t other_context = NIBBLE_GET(line_meta, other_index) & 0x03U;
            if (other_context == context)
                continue;
            competition += pairwise_utility[context][other_context];
            opponents++;
        }
        if (opponents != 0)
            competition /= opponents;

        // Higher scores mean stronger protection; age is intentionally coarse.
        int32_t score = 2 * (int32_t)cohort_utility[context]
                      + PAIR_WEIGHT * competition
                      + 2 * (7 - (int32_t)age);
        if (meta & 0x08U)
            score += 20; // short-lived writeback grace, distinct from long-term value

        if (score < lowest_score) {
            lowest_score = score;
            victim = way;
        }
    }

    pending_way = victim;
    tie_cursor = (tie_cursor + 1U) & 0x0FU;

    // Grace lasts through one replacement decision in this set.
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        uint32_t index = set * LLC_WAYS + way;
        uint8_t meta = NIBBLE_GET(line_meta, index);
        if (meta & 0x08U)
            NIBBLE_SET(line_meta, index, meta & 0x07U);
    }

    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t victim_addr, uint32_t type, uint8_t hit)
{
    uint8_t demand_access = (type == LOAD || type == RFO);
    if (demand_access)
        classify_demand_line(paddr >> 6);

    if (way >= LLC_WAYS) {
        pending_valid = 0;
        return;
    }

    uint32_t index = set * LLC_WAYS + way;
    uint8_t meta = NIBBLE_GET(line_meta, index);
    uint8_t av = NIBBLE_GET(age_valid, index);
    uint8_t was_valid = (av & 0x08U) != 0;
    uint8_t was_empty = (pending_valid && pending_set == set &&
                         pending_way == way && pending_empty);
    if (was_empty)
        was_valid = 0;

    if (!hit) {
        if (was_valid) {
            uint32_t old_context = meta & 0x03U;
            int32_t updated = cohort_utility[old_context];
            if (meta & 0x04U)
                updated += 2; // observed demand reuse before eviction
            else if ((av & 0x07U) >= MIN_AGE_FOR_CENSOR)
                updated -= 1; // censor negative evidence for insufficient exposure
            cohort_utility[old_context] = clamp_cohort(updated);
        }

        uint8_t new_meta = (uint8_t)(current_context & 0x03U);
        if (type == WRITEBACK)
            new_meta |= 0x08U;
        NIBBLE_SET(line_meta, index, new_meta);
    } else {
        uint32_t context = meta & 0x03U;
        if (demand_access) {
            if (meta & 0x08U) {
                cohort_utility[context] = clamp_cohort((int32_t)cohort_utility[context] + 2);
                meta &= (uint8_t)~0x08U;
            }
            meta |= 0x04U;

            // A demand hit is a direct competitive outcome: reward its cohort
            // relative to the other live cohorts sharing this set.
            for (uint32_t other = 0; other < LLC_WAYS; other++) {
                if (other == way)
                    continue;
                uint32_t other_index = set * LLC_WAYS + other;
                uint8_t other_av = NIBBLE_GET(age_valid, other_index);
                if (!(other_av & 0x08U))
                    continue;
                uint32_t other_context = NIBBLE_GET(line_meta, other_index) & 0x03U;
                if (other_context == context)
                    continue;
                pairwise_utility[context][other_context] =
                    clamp_pairwise((int32_t)pairwise_utility[context][other_context] + 1);
                pairwise_utility[other_context][context] =
                    clamp_pairwise((int32_t)pairwise_utility[other_context][context] - 1);
            }
        } else if (type == WRITEBACK) {
            meta |= 0x08U;
        }
        NIBBLE_SET(line_meta, index, meta);
    }

    // Saturating per-set age buckets plus a valid bit; touched/filled line is age 0.
    for (uint32_t other = 0; other < LLC_WAYS; other++) {
        if (other == way)
            continue;
        uint32_t other_index = set * LLC_WAYS + other;
        uint8_t other_av = NIBBLE_GET(age_valid, other_index);
        if (other_av & 0x08U) {
            uint8_t age = other_av & 0x07U;
            if (age < 7)
                age++;
            NIBBLE_SET(age_valid, other_index, (uint8_t)(0x08U | age));
        }
    }
    NIBBLE_SET(age_valid, index, 0x08U);
    pending_valid = 0;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}