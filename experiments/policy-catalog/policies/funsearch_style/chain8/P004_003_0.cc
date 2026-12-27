#include "../inc/champsim_crc2.h"
#include <iostream>
#include <cstdint>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define LLC_LINES (LLC_SETS * LLC_WAYS)

// Metadata: 4-bit LRU ranks (16 KiB), 2-bit RRPVs (8 KiB),
// and valid bits (4 KiB): 28 KiB total.
static uint8_t lru_rank_packed[LLC_LINES / 2];
static uint8_t rrpv_packed[LLC_LINES / 4];
static uint8_t valid_packed[LLC_LINES / 8];
static uint16_t selector;
static uint32_t random_state;

static inline uint32_t line_index(uint32_t set, uint32_t way)
{
    return set * LLC_WAYS + way;
}

static inline uint8_t get_lru_rank(uint32_t idx)
{
    const uint8_t byte = lru_rank_packed[idx >> 1];
    return (idx & 1u) ? static_cast<uint8_t>(byte >> 4)
                      : static_cast<uint8_t>(byte & 0x0f);
}

static inline void set_lru_rank(uint32_t idx, uint8_t value)
{
    const uint32_t shift = (idx & 1u) ? 4u : 0u;
    const uint8_t mask = static_cast<uint8_t>(0x0f << shift);
    lru_rank_packed[idx >> 1] = static_cast<uint8_t>(
        (lru_rank_packed[idx >> 1] & static_cast<uint8_t>(~mask)) |
        ((value & 0x0f) << shift));
}

static inline uint8_t get_rrpv(uint32_t idx)
{
    const uint32_t shift = (idx & 3u) * 2u;
    return static_cast<uint8_t>((rrpv_packed[idx >> 2] >> shift) & 0x03u);
}

static inline void set_rrpv(uint32_t idx, uint8_t value)
{
    const uint32_t shift = (idx & 3u) * 2u;
    const uint8_t mask = static_cast<uint8_t>(0x03u << shift);
    rrpv_packed[idx >> 2] = static_cast<uint8_t>(
        (rrpv_packed[idx >> 2] & static_cast<uint8_t>(~mask)) |
        ((value & 0x03u) << shift));
}

static inline bool get_valid(uint32_t idx)
{
    return ((valid_packed[idx >> 3] >> (idx & 7u)) & 1u) != 0;
}

static inline void set_valid(uint32_t idx, bool value)
{
    const uint8_t mask = static_cast<uint8_t>(1u << (idx & 7u));
    if (value)
        valid_packed[idx >> 3] |= mask;
    else
        valid_packed[idx >> 3] &= static_cast<uint8_t>(~mask);
}

// Disjoint sampled leader sets: residue 0 uses LRU, residue 1 uses BRRIP.
static inline bool is_lru_leader(uint32_t set)
{
    return (set & 63u) == 0;
}

static inline bool is_brrip_leader(uint32_t set)
{
    return (set & 63u) == 1;
}

static inline bool use_brrip(uint32_t set)
{
    if (is_lru_leader(set))
        return false;
    if (is_brrip_leader(set))
        return true;
    return selector >= 512;
}

static inline uint32_t next_random()
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static void lru_insert_mru(uint32_t set, uint32_t way)
{
    const uint32_t idx = line_index(set, way);
    for (uint32_t other = 0; other < LLC_WAYS; ++other) {
        if (other == way)
            continue;
        const uint32_t other_idx = line_index(set, other);
        if (get_valid(other_idx)) {
            const uint8_t rank = get_lru_rank(other_idx);
            if (rank < 15)
                set_lru_rank(other_idx, static_cast<uint8_t>(rank + 1));
        }
    }
    set_lru_rank(idx, 0);
}

static void lru_touch(uint32_t set, uint32_t way)
{
    const uint32_t idx = line_index(set, way);
    const uint8_t old_rank = get_lru_rank(idx);
    for (uint32_t other = 0; other < LLC_WAYS; ++other) {
        if (other == way)
            continue;
        const uint32_t other_idx = line_index(set, other);
        if (get_valid(other_idx) && get_lru_rank(other_idx) < old_rank)
            set_lru_rank(other_idx, static_cast<uint8_t>(get_lru_rank(other_idx) + 1));
    }
    set_lru_rank(idx, 0);
}

void InitReplacementState()
{
    std::cout << "Initialize Adaptive LRU/BRRIP replacement state" << std::endl;
    for (uint32_t i = 0; i < LLC_LINES / 2; ++i)
        lru_rank_packed[i] = 0;
    for (uint32_t i = 0; i < LLC_LINES / 4; ++i)
        rrpv_packed[i] = 0;
    for (uint32_t i = 0; i < LLC_LINES / 8; ++i)
        valid_packed[i] = 0;
    selector = 512;
    random_state = 0x6d2b79f5u;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    // A demand miss in a leader set trains the choice for follower sets.
    if (type == 0 || type == 1) {
        if (is_lru_leader(set)) {
            if (selector < 1023)
                ++selector;
        } else if (is_brrip_leader(set)) {
            if (selector > 0)
                --selector;
        }
    }

    if (!use_brrip(set)) {
        uint32_t victim = 0;
        uint8_t oldest = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint8_t rank = get_lru_rank(line_index(set, way));
            if (way == 0 || rank > oldest) {
                oldest = rank;
                victim = way;
            }
        }
        return victim;
    }

    // BRRIP: choose an RRPV-3 line; age all valid lines until one exists.
    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            if (get_rrpv(line_index(set, way)) == 3)
                return way;
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint32_t idx = line_index(set, way);
            const uint8_t value = get_rrpv(idx);
            if (current_set[way].valid && value < 3)
                set_rrpv(idx, static_cast<uint8_t>(value + 1));
        }
    }
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;
    (void)PC;
    (void)victim_addr;
    (void)type;

    // This policy never bypasses. Ignore any out-of-range callback defensively.
    if (way >= LLC_WAYS)
        return;

    const uint32_t idx = line_index(set, way);
    if (hit) {
        if (!get_valid(idx))
            set_valid(idx, true);
        lru_touch(set, way);
        set_rrpv(idx, 0);
        return;
    }

    set_valid(idx, true);

    // Keep both candidate policies' metadata current in every set.
    lru_insert_mru(set, way);
    // BRRIP usually inserts at RRPV 3 and occasionally at RRPV 2.
    set_rrpv(idx, (next_random() & 31u) == 0 ? 2 : 3);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}