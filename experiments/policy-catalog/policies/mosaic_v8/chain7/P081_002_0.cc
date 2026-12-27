#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define COHORTS 4
#define SKETCH_WORDS 4
#define SKETCH_BITS (SKETCH_WORDS * 64)
#define COHORT_MATCH_BITS 5

struct CohortRecord {
    uint8_t counters[SKETCH_BITS];
    uint64_t present[SKETCH_WORDS];
    uint32_t last_seen;
    uint8_t confidence;
    uint8_t valid;
};

static uint8_t line_signature[LLC_SETS][LLC_WAYS / 2];
static CohortRecord cohorts[COHORTS];
static uint64_t active_sketch[SKETCH_WORDS];
static uint32_t demand_window_count;
static uint32_t cohort_epoch;
static uint32_t rotation_seed;

static uint64_t mix64(uint64_t value)
{
    value ^= value >> 30;
    value *= UINT64_C(0xbf58476d1ce4e5b9);
    value ^= value >> 27;
    value *= UINT64_C(0x94d049bb133111eb);
    value ^= value >> 31;
    return value;
}

static void line_hashes(uint64_t line_address, uint32_t &first, uint32_t &second)
{
    const uint64_t h1 = mix64(line_address ^ UINT64_C(0x9e3779b97f4a7c15));
    const uint64_t h2 = mix64(line_address ^ UINT64_C(0xd1b54a32d192ed03));
    first = static_cast<uint32_t>(h1 & (SKETCH_BITS - 1));
    second = static_cast<uint32_t>(h2 & (SKETCH_BITS - 1));
}

static void add_line_to_sketch(uint64_t line_address)
{
    uint32_t first, second;
    line_hashes(line_address, first, second);
    active_sketch[first >> 6] |= UINT64_C(1) << (first & 63);
    active_sketch[second >> 6] |= UINT64_C(1) << (second & 63);
}

static uint32_t popcount64(uint64_t value)
{
    uint32_t count = 0;
    while (value != 0) {
        value &= value - 1;
        ++count;
    }
    return count;
}

static uint32_t sketch_overlap(const uint64_t *sketch, const uint64_t *present)
{
    uint32_t overlap = 0;
    for (uint32_t word = 0; word < SKETCH_WORDS; ++word)
        overlap += popcount64(sketch[word] & present[word]);
    return overlap;
}

static int best_matching_cohort(const uint64_t *sketch)
{
    int best = -1;
    uint32_t best_overlap = 0;

    for (uint32_t slot = 0; slot < COHORTS; ++slot) {
        if (!cohorts[slot].valid || cohorts[slot].confidence == 0)
            continue;
        const uint32_t overlap = sketch_overlap(sketch, cohorts[slot].present);
        if (overlap > best_overlap) {
            best_overlap = overlap;
            best = static_cast<int>(slot);
        }
    }

    if (best_overlap < COHORT_MATCH_BITS)
        return -1;
    return best;
}

static uint8_t get_signature(uint32_t set, uint32_t way)
{
    const uint8_t packed = line_signature[set][way >> 1];
    return (way & 1) ? static_cast<uint8_t>(packed >> 4)
                     : static_cast<uint8_t>(packed & 0x0f);
}

static void set_signature(uint32_t set, uint32_t way, uint8_t signature)
{
    uint8_t &packed = line_signature[set][way >> 1];
    signature &= 0x0f;
    if (way & 1)
        packed = static_cast<uint8_t>((packed & 0x0f) | (signature << 4));
    else
        packed = static_cast<uint8_t>((packed & 0xf0) | signature);
}

static void clear_cohort_membership(uint32_t slot)
{
    const uint8_t keep_mask = static_cast<uint8_t>(~(1u << slot));
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            set_signature(set, way, static_cast<uint8_t>(get_signature(set, way) & keep_mask));
    }
}

static void rebuild_present(CohortRecord &record)
{
    for (uint32_t word = 0; word < SKETCH_WORDS; ++word)
        record.present[word] = 0;

    for (uint32_t bit = 0; bit < SKETCH_BITS; ++bit) {
        if (record.counters[bit] != 0)
            record.present[bit >> 6] |= UINT64_C(1) << (bit & 63);
    }
}

static void finish_demand_window()
{
    ++cohort_epoch;
    const int matched = best_matching_cohort(active_sketch);

    for (uint32_t slot = 0; slot < COHORTS; ++slot) {
        CohortRecord &record = cohorts[slot];
        if (!record.valid)
            continue;

        if ((cohort_epoch & 7u) == 0) {
            for (uint32_t bit = 0; bit < SKETCH_BITS; ++bit) {
                if (record.counters[bit] != 0)
                    --record.counters[bit];
            }
        }
        if ((cohort_epoch & 3u) == 0 && record.confidence != 0)
            --record.confidence;
    }

    uint32_t destination;
    if (matched >= 0) {
        destination = static_cast<uint32_t>(matched);
        CohortRecord &record = cohorts[destination];
        if (record.confidence < 3)
            ++record.confidence;
        record.last_seen = cohort_epoch;
        for (uint32_t word = 0; word < SKETCH_WORDS; ++word) {
            uint64_t bits = active_sketch[word];
            while (bits != 0) {
                const uint32_t bit_in_word = popcount64(bits & (~bits + 1)) - 1;
                const uint32_t bit = word * 64 + bit_in_word;
                if (record.counters[bit] < 3)
                    ++record.counters[bit];
                bits &= bits - 1;
            }
        }
    } else {
        int replace = -1;
        for (uint32_t slot = 0; slot < COHORTS; ++slot) {
            if (!cohorts[slot].valid) {
                replace = static_cast<int>(slot);
                break;
            }
            if (replace < 0 || cohorts[slot].confidence < cohorts[replace].confidence ||
                (cohorts[slot].confidence == cohorts[replace].confidence &&
                 cohorts[slot].last_seen < cohorts[replace].last_seen))
                replace = static_cast<int>(slot);
        }
        destination = static_cast<uint32_t>(replace);
        if (cohorts[destination].valid)
            clear_cohort_membership(destination);

        CohortRecord &record = cohorts[destination];
        for (uint32_t bit = 0; bit < SKETCH_BITS; ++bit)
            record.counters[bit] = 0;
        for (uint32_t word = 0; word < SKETCH_WORDS; ++word) {
            uint64_t bits = active_sketch[word];
            while (bits != 0) {
                const uint32_t bit_in_word = popcount64(bits & (~bits + 1)) - 1;
                record.counters[word * 64 + bit_in_word] = 1;
                bits &= bits - 1;
            }
        }
        record.confidence = 1;
        record.valid = 1;
        record.last_seen = cohort_epoch;
    }

    for (uint32_t slot = 0; slot < COHORTS; ++slot) {
        if (cohorts[slot].valid)
            rebuild_present(cohorts[slot]);
    }

    for (uint32_t word = 0; word < SKETCH_WORDS; ++word)
        active_sketch[word] = 0;
    demand_window_count = 0;
}

void InitReplacementState()
{
    cout << "Initialize Cross-Set Co-Demand Cohort Affinity replacement state" << endl;

    for (uint32_t set = 0; set < LLC_SETS; ++set)
        for (uint32_t byte = 0; byte < LLC_WAYS / 2; ++byte)
            line_signature[set][byte] = 0;

    for (uint32_t slot = 0; slot < COHORTS; ++slot) {
        cohorts[slot].valid = 0;
        cohorts[slot].confidence = 0;
        cohorts[slot].last_seen = 0;
        for (uint32_t bit = 0; bit < SKETCH_BITS; ++bit)
            cohorts[slot].counters[bit] = 0;
        for (uint32_t word = 0; word < SKETCH_WORDS; ++word)
            cohorts[slot].present[word] = 0;
    }

    for (uint32_t word = 0; word < SKETCH_WORDS; ++word)
        active_sketch[word] = 0;
    demand_window_count = 0;
    cohort_epoch = 0;
    rotation_seed = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    uint8_t active_mask = 0;
    for (uint32_t slot = 0; slot < COHORTS; ++slot)
        if (cohorts[slot].valid && cohorts[slot].confidence >= 2)
            active_mask |= static_cast<uint8_t>(1u << slot);

    const uint32_t start = static_cast<uint32_t>(mix64((static_cast<uint64_t>(set) << 32) ^ rotation_seed) & (LLC_WAYS - 1));
    ++rotation_seed;

    uint32_t victim = start;
    uint32_t lowest_score = LLC_WAYS + 1;
    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        const uint8_t membership = static_cast<uint8_t>(get_signature(set, way) & active_mask);
        const uint32_t score = popcount64(membership);
        if (score < lowest_score) {
            lowest_score = score;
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
    (void)PC;
    (void)victim_addr;

    if (way >= LLC_WAYS)
        return;

    if (!hit)
        set_signature(set, way, 0);

    if (type != LOAD && type != RFO)
        return;

    const uint64_t line_address = paddr >> 6;
    const int cohort = best_matching_cohort(active_sketch);
    if (cohort >= 0)
        set_signature(set, way, static_cast<uint8_t>(get_signature(set, way) | (1u << cohort)));

    add_line_to_sketch(line_address);
    ++demand_window_count;
    if (demand_window_count >= 64)
        finish_demand_window();
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}