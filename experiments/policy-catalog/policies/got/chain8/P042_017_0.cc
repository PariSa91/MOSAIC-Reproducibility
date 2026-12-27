#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// Packed metadata: 16 KiB ranks, 4 KiB valid masks, 4 KiB protected
// masks, and 4 KiB of two-bit RRPVs (28 KiB total).
static uint8_t rank_bits[LLC_SETS][8];
static uint16_t valid_mask[LLC_SETS];
static uint16_t protected_mask[LLC_SETS];
static uint8_t rrpv_bits[LLC_SETS][4];
static int16_t selector;

static uint8_t GetRank(uint32_t set, uint32_t way)
{
    const uint32_t byte = way >> 1;
    const uint32_t shift = (way & 1u) * 4u;
    return (uint8_t)((rank_bits[set][byte] >> shift) & 0x0Fu);
}

static void SetRank(uint32_t set, uint32_t way, uint8_t rank)
{
    const uint32_t byte = way >> 1;
    const uint32_t shift = (way & 1u) * 4u;
    const uint8_t mask = (uint8_t)(0x0Fu << shift);
    rank_bits[set][byte] = (uint8_t)((rank_bits[set][byte] & (uint8_t)~mask) |
                                      (uint8_t)((rank & 0x0Fu) << shift));
}

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    const uint32_t byte = way >> 2;
    const uint32_t shift = (way & 3u) * 2u;
    return (uint8_t)((rrpv_bits[set][byte] >> shift) & 0x03u);
}

static void SetRRPV(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t byte = way >> 2;
    const uint32_t shift = (way & 3u) * 2u;
    const uint8_t mask = (uint8_t)(0x03u << shift);
    rrpv_bits[set][byte] = (uint8_t)((rrpv_bits[set][byte] & (uint8_t)~mask) |
                                      (uint8_t)((value & 0x03u) << shift));
}

static uint32_t CountBits(uint16_t value)
{
    uint32_t count = 0;
    while (value) {
        value &= (uint16_t)(value - 1u);
        ++count;
    }
    return count;
}

static bool UseSecondHitPolicy(uint32_t set)
{
    const uint32_t leader = set & 63u;
    if (leader == 0u)
        return true;                 // 2Q leader
    if (leader == 1u)
        return false;                // SRRIP leader
    return selector >= 0;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 8; ++i)
            rank_bits[set][i] = 0;
        for (uint32_t i = 0; i < 4; ++i)
            rrpv_bits[set][i] = 0;
        valid_mask[set] = 0;
        protected_mask[set] = 0;
    }
    selector = 0;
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

    if (UseSecondHitPolicy(set)) {
        uint32_t victim = 0;
        uint8_t oldest_rank = 0;
        bool found = false;

        // Evict the oldest probationary line first.
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (protected_mask[set] & (uint16_t)(1u << way))
                continue;
            const uint8_t rank = GetRank(set, way);
            if (!found || rank > oldest_rank) {
                found = true;
                oldest_rank = rank;
                victim = way;
            }
        }
        if (found)
            return victim;

        // Defensive fallback if all lines are marked protected.
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint8_t rank = GetRank(set, way);
            if (way == 0 || rank > oldest_rank) {
                oldest_rank = rank;
                victim = way;
            }
        }
        return victim;
    }

    // SRRIP: age the set until a line reaches RRPV 3.
    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            if (GetRRPV(set, way) == 3u)
                return way;

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint8_t value = GetRRPV(set, way);
            if (value < 3u)
                SetRRPV(set, way, (uint8_t)(value + 1u));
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

    if (set >= LLC_SETS || way >= LLC_WAYS)
        return; // A bypass notification, if issued by the simulator.

    // Misses in the two groups of leader sets steer follower sets toward the
    // policy with fewer observed fills/misses.
    if (!hit) {
        const uint32_t leader = set & 63u;
        if (leader == 0u && selector > -1023)
            --selector;               // 2Q leader missed: favor SRRIP
        else if (leader == 1u && selector < 1023)
            ++selector;               // SRRIP leader missed: favor 2Q
    }

    const uint16_t way_bit = (uint16_t)(1u << way);
    const bool was_valid = (valid_mask[set] & way_bit) != 0;
    const uint8_t old_rank = was_valid ? GetRank(set, way) : 16u;

    // Maintain LRU order for the 2Q policy, including while it is not selected.
    for (uint32_t other = 0; other < LLC_WAYS; ++other) {
        const uint16_t other_bit = (uint16_t)(1u << other);
        if (other == way || !(valid_mask[set] & other_bit))
            continue;
        const uint8_t rank = GetRank(set, other);
        if (rank < old_rank && rank < 15u)
            SetRank(set, other, (uint8_t)(rank + 1u));
    }
    SetRank(set, way, 0);
    valid_mask[set] |= way_bit;

    if (!hit) {
        protected_mask[set] &= (uint16_t)~way_bit;
        SetRRPV(set, way, 2u);       // SRRIP distant-re-use insertion
        return;
    }

    SetRRPV(set, way, 0u);
    if (!(protected_mask[set] & way_bit)) {
        protected_mask[set] |= way_bit;
        if (CountBits(protected_mask[set]) > (LLC_WAYS / 2u)) {
            uint32_t demote = way;
            uint8_t demote_rank = 0;
            bool have_demote = false;
            for (uint32_t candidate = 0; candidate < LLC_WAYS; ++candidate) {
                if (candidate == way ||
                    !(protected_mask[set] & (uint16_t)(1u << candidate)))
                    continue;
                const uint8_t rank = GetRank(set, candidate);
                if (!have_demote || rank > demote_rank) {
                    have_demote = true;
                    demote = candidate;
                    demote_rank = rank;
                }
            }
            if (have_demote)
                protected_mask[set] &= (uint16_t)~(1u << demote);
        }
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}