#include "../inc/champsim_crc2.h"
#include <cstdint>
#include <iostream>

static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;
static const uint32_t LLC_LINES = LLC_SETS * LLC_WAYS;

// Per-line metadata: 4-bit signature (zero means no tracked line),
// one reuse bit, and a 2-bit RRPV. Total: 28 KiB.
static uint8_t line_meta_packed[(LLC_LINES * 7u + 7u) / 8u];
static uint8_t reuse_predictor[16];
static uint16_t policy_cost[3];
static uint32_t leader_events;
static uint32_t bip_counter;
static uint8_t pending_policy[LLC_SETS];

static inline uint32_t line_index(uint32_t set, uint32_t way)
{
    return set * LLC_WAYS + way;
}

static inline uint8_t get_line_meta(uint32_t idx)
{
    const uint32_t bit = idx * 7u;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;
    uint16_t value = line_meta_packed[byte];
    if (shift > 1u)
        value |= static_cast<uint16_t>(line_meta_packed[byte + 1u]) << 8;
    return static_cast<uint8_t>((value >> shift) & 0x7fu);
}

static inline void set_line_meta(uint32_t idx, uint8_t meta)
{
    const uint32_t bit = idx * 7u;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;
    uint16_t value = line_meta_packed[byte];
    if (shift > 1u)
        value |= static_cast<uint16_t>(line_meta_packed[byte + 1u]) << 8;
    const uint16_t mask = static_cast<uint16_t>(0x7fu << shift);
    value = static_cast<uint16_t>((value & static_cast<uint16_t>(~mask)) |
                                  (static_cast<uint16_t>(meta & 0x7fu) << shift));
    line_meta_packed[byte] = static_cast<uint8_t>(value & 0xffu);
    if (shift > 1u)
        line_meta_packed[byte + 1u] = static_cast<uint8_t>(value >> 8);
}

static inline uint8_t pc_signature(uint64_t PC)
{
    uint64_t x = PC >> 2;
    x ^= x >> 17;
    x ^= x >> 9;
    x ^= x >> 5;
    return static_cast<uint8_t>((x % 15u) + 1u);
}

static inline void train_up(uint8_t signature)
{
    const uint32_t idx = static_cast<uint32_t>(signature - 1u);
    if (reuse_predictor[idx] < 3u)
        ++reuse_predictor[idx];
}

static inline void train_down(uint8_t signature)
{
    const uint32_t idx = static_cast<uint32_t>(signature - 1u);
    if (reuse_predictor[idx] > 0u)
        --reuse_predictor[idx];
}

static inline bool is_leader(uint32_t set, uint32_t policy)
{
    return (set & 63u) == policy;
}

static inline void record_leader_miss(uint32_t policy)
{
    if (policy_cost[policy] < 4095u)
        ++policy_cost[policy];
    ++leader_events;
    if (leader_events >= 2048u) {
        policy_cost[0] >>= 1;
        policy_cost[1] >>= 1;
        policy_cost[2] >>= 1;
        leader_events = 0;
    }
}

static inline uint8_t choose_policy(uint32_t set)
{
    if (is_leader(set, 0u))
        return 0u; // conventional SRRIP insertion
    if (is_leader(set, 1u))
        return 1u; // SHiP-guided insertion
    if (is_leader(set, 2u))
        return 2u; // BIP-style insertion

    // Lower sampled replacement-miss cost wins. Prefer SHiP on ties.
    uint8_t best = 1u;
    for (uint8_t policy = 0u; policy < 3u; ++policy) {
        if (policy_cost[policy] < policy_cost[best])
            best = policy;
    }
    return best;
}

void InitReplacementState()
{
    std::cout << "Initialize Adaptive Three-Way Set-Dueling RRIP replacement state" << std::endl;
    for (uint32_t i = 0; i < (LLC_LINES * 7u + 7u) / 8u; ++i)
        line_meta_packed[i] = 0;
    for (uint32_t i = 0; i < 16u; ++i)
        reuse_predictor[i] = 1u;
    for (uint32_t i = 0; i < 3u; ++i)
        policy_cost[i] = 0u;
    for (uint32_t i = 0; i < LLC_SETS; ++i)
        pending_policy[i] = 1u;
    leader_events = 0u;
    bip_counter = 0u;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid) {
            // Do not mistake stale metadata in an empty way for an eviction.
            set_line_meta(line_index(set, way), 0u);
            pending_policy[set] = choose_policy(set);
            return way;
        }
    }

    // Leader-set misses provide the sampled costs used by follower sets.
    if (is_leader(set, 0u))
        record_leader_miss(0u);
    else if (is_leader(set, 1u))
        record_leader_miss(1u);
    else if (is_leader(set, 2u))
        record_leader_miss(2u);

    pending_policy[set] = choose_policy(set);

    // RRIP victim selection is common to all insertion strategies.
    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint8_t meta = get_line_meta(line_index(set, way));
            if (current_set[way].valid && (meta & 3u) == 3u)
                return way;
        }
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (!current_set[way].valid)
                continue;
            const uint32_t idx = line_index(set, way);
            const uint8_t meta = get_line_meta(idx);
            const uint8_t rrpv = meta & 3u;
            if (rrpv < 3u)
                set_line_meta(idx, static_cast<uint8_t>((meta & 0x7cu) | (rrpv + 1u)));
        }
    }
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;
    (void)victim_addr;

    // This policy never bypasses, but tolerate a bypass callback defensively.
    if (way >= LLC_WAYS)
        return;

    const uint32_t idx = line_index(set, way);
    uint8_t meta = get_line_meta(idx);
    uint8_t signature = static_cast<uint8_t>((meta >> 3) & 0x0fu);
    const bool reused = (meta & 4u) != 0u;

    if (hit) {
        if (!reused) {
            if (signature == 0u)
                signature = pc_signature(PC);
            train_up(signature);
        }
        meta = static_cast<uint8_t>((signature << 3) | 4u); // reused, RRPV 0
        set_line_meta(idx, meta);
        return;
    }

    // A nonzero signature indicates a tracked resident line was evicted.
    if (signature != 0u && !reused)
        train_down(signature);

    signature = pc_signature(PC);
    const uint8_t policy = pending_policy[set];
    const bool low_priority = (type == 2u || type == 3u);
    uint8_t insertion_rrpv = 3u;

    if (policy == 0u) {
        // SRRIP: give ordinary demand a moderate initial priority.
        insertion_rrpv = low_priority ? 3u : 2u;
    } else if (policy == 1u) {
        // SHiP: protect lines whose generating PC predicts reuse.
        const bool predicts_reuse = reuse_predictor[signature - 1u] >= 2u;
        if (predicts_reuse)
            insertion_rrpv = low_priority ? 2u : 1u;
    } else {
        // BIP: mostly insert at distant re-reference, occasionally at 2.
        ++bip_counter;
        if (!low_priority && (bip_counter & 31u) == 0u)
            insertion_rrpv = 2u;
    }

    set_line_meta(idx, static_cast<uint8_t>((signature << 3) | insertion_rrpv));
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}