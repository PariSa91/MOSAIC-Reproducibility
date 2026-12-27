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

#define LLC_SETS 2048
#define LLC_WAYS 16

static const uint32_t WB_HORIZON = 8;
static const uint32_t WB_URGENCY_WEIGHT = 2;
static const uint32_t FAST_DEMAND_RETURN_WEIGHT = 1;

// Per set: 3-bit exposure age per way, 1-bit lifecycle class per way,
// four 2-bit delay bins, two 16-bit ghosts, six 2-bit outcomes, and a cursor.
// Total policy metadata is 16 bytes per set (32 KiB).
static uint8_t resident_age[LLC_SETS][6];
static uint8_t resident_life[LLC_SETS][2];
static uint8_t delay_hist[LLC_SETS];
static uint16_t ghost_table[LLC_SETS][2];
static uint16_t outcomes[LLC_SETS];
static uint8_t cursor[LLC_SETS];

static uint8_t get_age(uint32_t set, uint32_t way)
{
    const uint32_t bit = way * 3U;
    const uint32_t byte_index = bit >> 3;
    const uint32_t shift = bit & 7U;
    uint32_t value = resident_age[set][byte_index] >> shift;
    if (shift > 5U)
        value |= static_cast<uint32_t>(resident_age[set][byte_index + 1U]) << (8U - shift);
    return static_cast<uint8_t>(value & 7U);
}

static void set_age(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t bit = way * 3U;
    const uint32_t byte_index = bit >> 3;
    const uint32_t shift = bit & 7U;
    const uint16_t mask = static_cast<uint16_t>(7U << shift);
    uint16_t pair = resident_age[set][byte_index];
    if (shift > 5U)
        pair |= static_cast<uint16_t>(resident_age[set][byte_index + 1U]) << 8;
    pair = static_cast<uint16_t>((pair & ~mask) | ((value & 7U) << shift));
    resident_age[set][byte_index] = static_cast<uint8_t>(pair & 0xffU);
    if (shift > 5U)
        resident_age[set][byte_index + 1U] = static_cast<uint8_t>(pair >> 8);
}

static uint8_t get_life(uint32_t set, uint32_t way)
{
    return static_cast<uint8_t>((resident_life[set][way >> 3] >> (way & 7U)) & 1U);
}

static void set_life(uint32_t set, uint32_t way, uint8_t value)
{
    uint8_t &byte = resident_life[set][way >> 3];
    const uint8_t mask = static_cast<uint8_t>(1U << (way & 7U));
    byte = value ? static_cast<uint8_t>(byte | mask)
                 : static_cast<uint8_t>(byte & ~mask);
}

static uint32_t get_outcome(uint32_t set, uint32_t index)
{
    return (outcomes[set] >> (index * 2U)) & 3U;
}

static void set_outcome(uint32_t set, uint32_t index, uint32_t value)
{
    const uint32_t shift = index * 2U;
    const uint16_t mask = static_cast<uint16_t>(3U << shift);
    outcomes[set] = static_cast<uint16_t>((outcomes[set] & ~mask) |
                                          ((value & 3U) << shift));
}

static void record_outcome(uint32_t set, uint32_t life, uint32_t outcome,
                           uint32_t weight)
{
    const uint32_t index = life * 3U + outcome;
    uint32_t count = get_outcome(set, index);
    while (weight != 0 && count < 3U) {
        ++count;
        --weight;
    }
    set_outcome(set, index, count);
}

static uint16_t address_fingerprint(uint64_t byte_address)
{
    const uint64_t line = byte_address >> 6;
    uint64_t x = line >> 11;
    x ^= x >> 17;
    x ^= x >> 9;
    x *= 0x9e3779b97f4a7c15ULL;
    x ^= x >> 29;
    return static_cast<uint16_t>(x & 0x0fffU);
}

static uint32_t age_band(uint32_t age)
{
    if (age <= 1U) return 0U;
    if (age == 2U) return 1U;
    if (age <= 4U) return 2U;
    return 3U;
}

static uint32_t get_delay_count(uint32_t set, uint32_t bin)
{
    return (delay_hist[set] >> (bin * 2U)) & 3U;
}

static void increment_delay_count(uint32_t set, uint32_t bin)
{
    uint32_t count = get_delay_count(set, bin);
    if (count < 3U)
        ++count;
    const uint32_t shift = bin * 2U;
    delay_hist[set] = static_cast<uint8_t>((delay_hist[set] & ~(3U << shift)) |
                                           (count << shift));
}

static uint32_t writeback_hazard(uint32_t set, uint32_t age)
{
    if (age == 0U || age == 7U)
        return 0U;

    static const uint8_t representative_delay[4] = { 1, 2, 4, 6 };
    uint32_t still_exposed = 0;
    uint32_t arriving_soon = 0;

    // A unit prior in each bin keeps the learned estimate useful when evidence
    // is sparse; observed saturating counts add local per-set information.
    for (uint32_t bin = 0; bin < 4U; ++bin) {
        const uint32_t count = get_delay_count(set, bin) + 1U;
        const uint32_t delay = representative_delay[bin];
        if (delay > age) {
            still_exposed += count;
            if (delay <= age + WB_HORIZON)
                arriving_soon += count;
        }
    }

    if (still_exposed == 0U)
        return 0U;
    return (arriving_soon * 256U + still_exposed / 2U) / still_exposed;
}

static void train_ghost_match(uint32_t set, uint64_t paddr, uint32_t type)
{
    uint32_t outcome;
    if (type == 3U)
        outcome = 0U; // writeback returned after eviction
    else if (type == 0U || type == 1U)
        outcome = 1U; // demand returned after eviction
    else
        return;

    const uint16_t fp = address_fingerprint(paddr);
    for (uint32_t slot = 0; slot < 2U; ++slot) {
        uint16_t &entry = ghost_table[set][slot];
        if ((entry & 0x8000U) && ((entry & 0x0fffU) == fp)) {
            const uint32_t life = (entry >> 14) & 1U;
            const uint32_t return_age = (entry >> 12) & 3U;
            // Only quick demand returns receive extra long-term weight.
            // Writeback urgency is modeled separately by the resident hazard.
            const uint32_t weight = (outcome == 1U && return_age <= 1U) ?
                                    FAST_DEMAND_RETURN_WEIGHT : 1U;
            record_outcome(set, life, outcome, weight);
            entry = 0;
            return;
        }
    }
}

static void insert_ghost(uint32_t set, uint64_t victim_addr, uint32_t life,
                         uint32_t age)
{
    (void)age;
    const uint32_t slot = (cursor[set] >> 4) & 1U;
    uint16_t &entry = ghost_table[set][slot];
    if (entry & 0x8000U) {
        const uint32_t old_life = (entry >> 14) & 1U;
        // A replaced ghost is censored evidence, not proof of no return.
        record_outcome(set, old_life, 2U, 1U);
    }

    // Bits 12-13 now hold elapsed set accesses since eviction, initialized
    // to zero; they are advanced while the ghost remains resident.
    entry = static_cast<uint16_t>(0x8000U | ((life & 1U) << 14) |
                                  address_fingerprint(victim_addr));
}

static uint32_t long_term_value(uint32_t set, uint32_t life)
{
    const uint32_t wb = get_outcome(set, life * 3U);
    const uint32_t demand = get_outcome(set, life * 3U + 1U);
    const uint32_t no_return = get_outcome(set, life * 3U + 2U);
    const uint32_t total = wb + demand + no_return + 3U;
    return ((wb + demand) * 256U) / total;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 6U; ++i)
            resident_age[set][i] = 0xffU;
        resident_life[set][0] = 0;
        resident_life[set][1] = 0;
        delay_hist[set] = 0;
        ghost_table[set][0] = 0;
        ghost_table[set][1] = 0;
        outcomes[set] = 0;
        cursor[set] = 0;
    }
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;
    if (set >= LLC_SETS)
        set %= LLC_SETS;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    uint32_t victim = 0;
    uint32_t lowest_value = 0xffffffffU;
    const uint32_t start = cursor[set] & 15U;

    for (uint32_t step = 0; step < LLC_WAYS; ++step) {
        const uint32_t way = (start + step) & 15U;
        const uint32_t age = get_age(set, way);
        const uint32_t life = get_life(set, way);
        const uint32_t long_value = long_term_value(set, life);
        const uint32_t hazard = writeback_hazard(set, age);
        const uint32_t value = long_value + hazard * WB_URGENCY_WEIGHT;
        if (value < lowest_value) {
            lowest_value = value;
            victim = way;
        }
    }

    ++cursor[set];
    if ((cursor[set] & 63U) == 0U) {
        for (uint32_t i = 0; i < 6U; ++i)
            set_outcome(set, i, get_outcome(set, i) >> 1);
        for (uint32_t bin = 0; bin < 4U; ++bin) {
            const uint32_t shift = bin * 2U;
            const uint32_t count = get_delay_count(set, bin) >> 1;
            delay_hist[set] = static_cast<uint8_t>((delay_hist[set] & ~(3U << shift)) |
                                                   (count << shift));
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
    if (set >= LLC_SETS)
        set %= LLC_SETS;

    // Measure ghost latency in intervening demand opportunities, not in
    // writeback traffic. Saturation prevents stale ghosts wrapping to recent.
    if (type == 0U || type == 1U) {
        for (uint32_t slot = 0; slot < 2U; ++slot) {
            uint16_t &entry = ghost_table[set][slot];
            if (entry & 0x8000U) {
                const uint32_t ghost_age = (entry >> 12) & 3U;
                if (ghost_age < 3U)
                    entry = static_cast<uint16_t>((entry & 0xcfffU) |
                                                  ((ghost_age + 1U) << 12));
            }
        }
    }

    if (!hit)
        train_ghost_match(set, paddr, type);

    if (way >= LLC_WAYS)
        return;

    if (type == 0U || type == 1U) {
        for (uint32_t other = 0; other < LLC_WAYS; ++other) {
            const uint32_t age = get_age(set, other);
            if (age != 0U && age != 7U && age < 6U)
                set_age(set, other, static_cast<uint8_t>(age + 1U));
        }
    }

    if (!hit) {
        const uint32_t old_age = get_age(set, way);
        if (old_age != 7U)
            insert_ghost(set, victim_addr, get_life(set, way), old_age);
        set_life(set, way, 0U);
        set_age(set, way, 0U);
    }

    if (type == 3U) {
        const uint32_t age = get_age(set, way);
        if (hit && age != 0U && age != 7U)
            increment_delay_count(set, age_band(age));
        set_age(set, way, 0U);
        set_life(set, way, 1U);
    } else if (type == 0U || type == 1U) {
        // Both loads and RFOs can precede a later writeback; do not make RFO
        // the sole source of exposure state.
        set_age(set, way, 1U);
    }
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
