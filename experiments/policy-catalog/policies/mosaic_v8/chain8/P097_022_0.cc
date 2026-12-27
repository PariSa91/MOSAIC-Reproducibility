#include "../inc/champsim_crc2.h"

#define CONTEXT_DECAY_INTERVAL 4096
#define COHORT_DECAY_INTERVAL 2048
#define REGRET_WINDOW 256
#define COHORT_WEIGHT 5

static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;
static const uint32_t CONTEXT_COUNT = 8;
static const uint32_t LEDGER_ENTRIES = 64;

// Three bits per resident context code: six bytes per set.
static uint8_t resident_context[LLC_SETS][6];
// Two-bit fill generations, four bytes per set; one-bit cohort yield per way.
static uint8_t resident_generation[LLC_SETS][4];
static uint16_t cohort_yield[LLC_SETS];
static uint8_t tie_cursor[LLC_SETS];
static uint8_t context_value[CONTEXT_COUNT];

struct EvictionRecord {
    uint32_t stamp;
    uint32_t victim_hash;
    uint32_t survivor_generation;
    uint16_t set;
    uint16_t hit_mask;
    uint8_t victim_way;
    uint8_t valid;
};

static EvictionRecord ledger[LEDGER_ENTRIES];
static uint8_t ledger_cursor;
static uint16_t recent_demand_sets[4];
static uint32_t recent_set_count;
static uint32_t demand_clock;

static uint8_t GetResidentContext(uint32_t set, uint32_t way)
{
    const uint32_t bit = way * 3;
    uint8_t value = 0;
    for (uint32_t b = 0; b < 3; ++b) {
        const uint32_t pos = bit + b;
        value |= static_cast<uint8_t>(((resident_context[set][pos >> 3] >> (pos & 7)) & 1U) << b);
    }
    return value;
}

static void SetResidentContext(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t bit = way * 3;
    for (uint32_t b = 0; b < 3; ++b) {
        const uint32_t pos = bit + b;
        const uint8_t mask = static_cast<uint8_t>(1U << (pos & 7));
        uint8_t &byte = resident_context[set][pos >> 3];
        if ((value >> b) & 1U)
            byte |= mask;
        else
            byte &= static_cast<uint8_t>(~mask);
    }
}

static uint8_t GetGeneration(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3U) * 2U;
    return static_cast<uint8_t>((resident_generation[set][way >> 2] >> shift) & 3U);
}

static void AdvanceGeneration(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3U) * 2U;
    uint8_t &byte = resident_generation[set][way >> 2];
    const uint8_t generation = static_cast<uint8_t>(((byte >> shift) + 1U) & 3U);
    byte = static_cast<uint8_t>((byte & static_cast<uint8_t>(~(3U << shift))) | (generation << shift));
}

static uint32_t LineHash(uint64_t line_address)
{
    uint64_t x = line_address;
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return static_cast<uint32_t>(x ^ (x >> 32));
}

static uint8_t CurrentContextCode()
{
    uint32_t h = 0x9e3779b9U;
    for (uint32_t i = 0; i < recent_set_count; ++i) {
        h ^= static_cast<uint32_t>(recent_demand_sets[i]) + 0x9e3779b9U + (h << 6) + (h >> 2);
        h ^= h >> 16;
        h *= 0x7feb352dU;
        h ^= h >> 15;
    }
    return static_cast<uint8_t>(h & (CONTEXT_COUNT - 1));
}

static void AddDemandSet(uint32_t set)
{
    if (recent_set_count == 4) {
        for (uint32_t i = 0; i < 3; ++i)
            recent_demand_sets[i] = recent_demand_sets[i + 1];
        recent_set_count = 3;
    }
    recent_demand_sets[recent_set_count++] = static_cast<uint16_t>(set);
}

static bool RecordIsRecent(const EvictionRecord &record)
{
    return record.valid && static_cast<uint32_t>(demand_clock - record.stamp) <= REGRET_WINDOW;
}

static void MarkSurvivorDemandHit(uint32_t set, uint32_t way)
{
    const uint8_t generation = GetGeneration(set, way);
    const uint16_t way_bit = static_cast<uint16_t>(1U << way);
    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i) {
        EvictionRecord &record = ledger[i];
        if (!RecordIsRecent(record) || record.set != set || record.victim_way == way)
            continue;
        const uint32_t recorded = (record.survivor_generation >> (way * 2)) & 3U;
        if (recorded == generation)
            record.hit_mask |= way_bit;
    }
}

static void ResolveReturningDemandLine(uint32_t set, uint32_t line_hash)
{
    uint32_t selected = LEDGER_ENTRIES;
    uint32_t selected_age = 0xffffffffU;

    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i) {
        const EvictionRecord &record = ledger[i];
        if (RecordIsRecent(record) && record.set == set && record.victim_hash == line_hash) {
            const uint32_t age = demand_clock - record.stamp;
            if (age < selected_age) {
                selected = i;
                selected_age = age;
            }
        }
    }
    if (selected == LEDGER_ENTRIES)
        return;

    EvictionRecord &record = ledger[selected];
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (way == record.victim_way || (record.hit_mask & (1U << way)) == 0)
            continue;
        const uint32_t recorded = (record.survivor_generation >> (way * 2)) & 3U;
        if (recorded == GetGeneration(set, way))
            cohort_yield[set] |= static_cast<uint16_t>(1U << way);
    }
    record.valid = 0;
}

static void RecordDemandEviction(uint32_t set, uint32_t victim,
                                 const BLOCK *current_set)
{
    EvictionRecord &record = ledger[ledger_cursor];
    ledger_cursor = static_cast<uint8_t>((ledger_cursor + 1U) & (LEDGER_ENTRIES - 1U));

    record.stamp = demand_clock;
    record.victim_hash = LineHash(current_set[victim].address);
    record.set = static_cast<uint16_t>(set);
    record.victim_way = static_cast<uint8_t>(victim);
    record.hit_mask = 0;
    record.valid = 1;
    record.survivor_generation = 0;
    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        record.survivor_generation |= static_cast<uint32_t>(GetGeneration(set, way)) << (way * 2);
}

static void DecayState()
{
    for (uint32_t i = 0; i < CONTEXT_COUNT; ++i)
        if (context_value[i] != 0)
            --context_value[i];
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        cohort_yield[set] = 0;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 6; ++i)
            resident_context[set][i] = 0;
        for (uint32_t i = 0; i < 4; ++i)
            resident_generation[set][i] = 0;
        cohort_yield[set] = 0;
        tie_cursor[set] = 0;
    }
    for (uint32_t i = 0; i < CONTEXT_COUNT; ++i)
        context_value[i] = 0;
    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i) {
        ledger[i].stamp = 0;
        ledger[i].victim_hash = 0;
        ledger[i].survivor_generation = 0;
        ledger[i].set = 0;
        ledger[i].hit_mask = 0;
        ledger[i].victim_way = 0;
        ledger[i].valid = 0;
    }
    for (uint32_t i = 0; i < 4; ++i)
        recent_demand_sets[i] = 0;
    ledger_cursor = 0;
    recent_set_count = 0;
    demand_clock = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    const uint32_t s = set & (LLC_SETS - 1U);

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const bool demand = (type == 0 || type == 1);
    if (demand)
        ResolveReturningDemandLine(s, LineHash(paddr >> 6));

    uint32_t victim = tie_cursor[s] & (LLC_WAYS - 1U);
    int32_t best_score = 0x7fffffff;
    const uint32_t start = tie_cursor[s] & (LLC_WAYS - 1U);
    for (uint32_t step = 0; step < LLC_WAYS; ++step) {
        const uint32_t way = (start + step) & (LLC_WAYS - 1U);
        const uint32_t context = GetResidentContext(s, way);
        const uint32_t yielded = (cohort_yield[s] >> way) & 1U;
        const int32_t score = static_cast<int32_t>(context_value[context]) * 4 +
                              static_cast<int32_t>(yielded) * COHORT_WEIGHT;
        if (score < best_score) {
            best_score = score;
            victim = way;
        }
    }

    tie_cursor[s] = static_cast<uint8_t>((victim + 1U) & (LLC_WAYS - 1U));
    if (demand)
        RecordDemandEviction(s, victim, current_set);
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

    const uint32_t s = set & (LLC_SETS - 1U);
    const bool demand = (type == 0 || type == 1);

    if (demand) {
        if (hit) {
            const uint8_t old_context = GetResidentContext(s, way);
            if (context_value[old_context] < 7)
                ++context_value[old_context];
            MarkSurvivorDemandHit(s, way);
        } else {
            AdvanceGeneration(s, way);
            cohort_yield[s] &= static_cast<uint16_t>(~(1U << way));
        }

        AddDemandSet(s);
        SetResidentContext(s, way, CurrentContextCode());
        ++demand_clock;
        if ((demand_clock % CONTEXT_DECAY_INTERVAL) == 0 ||
            (demand_clock % COHORT_DECAY_INTERVAL) == 0)
            DecayState();
    } else if (!hit) {
        AdvanceGeneration(s, way);
        cohort_yield[s] &= static_cast<uint16_t>(~(1U << way));
        SetResidentContext(s, way, CurrentContextCode());
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}