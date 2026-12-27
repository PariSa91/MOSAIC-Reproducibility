#include "../inc/champsim_crc2.h"

#include <cstdint>

namespace {
static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;
static const uint32_t PC_COUNTERS = 8192;

// Two bits per line and one byte per PC signature: 16 KiB total.
static uint8_t rrpv_bits[(LLC_SETS * LLC_WAYS) / 4];
static uint8_t pc_confidence[PC_COUNTERS];
static uint16_t policy_selector;
static uint32_t brrip_counter;

inline uint32_t line_index(uint32_t set, uint32_t way)
{
    return set * LLC_WAYS + way;
}

inline uint32_t get_rrpv(uint32_t set, uint32_t way)
{
    const uint32_t line = line_index(set, way);
    return (rrpv_bits[line >> 2] >> ((line & 3u) * 2u)) & 3u;
}

inline void set_rrpv(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t line = line_index(set, way);
    const uint32_t shift = (line & 3u) * 2u;
    const uint8_t mask = static_cast<uint8_t>(3u << shift);
    rrpv_bits[line >> 2] = static_cast<uint8_t>(
        (rrpv_bits[line >> 2] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 3u) << shift));
}

inline uint32_t pc_index(uint64_t pc)
{
    uint64_t sig = pc >> 2;
    sig ^= sig >> 17;
    sig *= 0x9E3779B97F4A7C15ULL;
    sig ^= sig >> 29;
    sig *= 0xBF58476D1CE4E5B9ULL;
    sig ^= sig >> 31;
    return static_cast<uint32_t>(sig) & (PC_COUNTERS - 1u);
}

inline bool is_demand(uint32_t type)
{
    return type == LOAD || type == RFO;
}

inline bool is_srrip_leader(uint32_t set)
{
    return (set & 63u) == 0u;
}

inline bool is_brrip_leader(uint32_t set)
{
    return (set & 63u) == 1u;
}

inline uint32_t brrip_insertion_rrpv()
{
    return ((brrip_counter++ & 31u) == 0u) ? 2u : 3u;
}
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < sizeof(rrpv_bits); ++i)
        rrpv_bits[i] = 0xFF;

    // Start at moderate confidence: no PC is initially bypassed.
    for (uint32_t i = 0; i < PC_COUNTERS; ++i)
        pc_confidence[i] = 3u;

    policy_selector = 512u;
    brrip_counter = 0u;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)paddr;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const bool srrip_leader = is_srrip_leader(set);
    const bool brrip_leader = is_brrip_leader(set);

    // Keep leader sets as insertion-policy samples; never bypass writebacks,
    // prefetches, or accesses in those sampled sets.
    if (!srrip_leader && !brrip_leader && is_demand(type) &&
        pc_confidence[pc_index(PC)] == 0u)
        return 16u;

    // Full-set misses in leader sets steer follower-set insertion choices.
    if (srrip_leader) {
        if (policy_selector < 1023u)
            ++policy_selector;
    } else if (brrip_leader) {
        if (policy_selector > 0u)
            --policy_selector;
    }

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            if (current_set[way].valid && get_rrpv(set, way) == 3u)
                return way;

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (!current_set[way].valid)
                continue;
            const uint32_t value = get_rrpv(set, way);
            if (value < 3u)
                set_rrpv(set, way, value + 1u);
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

    const uint32_t signature = pc_index(PC);
    uint8_t &confidence = pc_confidence[signature];
    const bool demand = is_demand(type);

    if (hit) {
        if (way < LLC_WAYS)
            set_rrpv(set, way, 0u);
        if (demand) {
            const uint32_t raised = static_cast<uint32_t>(confidence) + 2u;
            confidence = static_cast<uint8_t>(raised > 7u ? 7u : raised);
        }
        return;
    }

    // Bypassed demand misses still reinforce the PC's low-reuse prediction.
    if (demand && confidence > 0u)
        --confidence;

    if (way >= LLC_WAYS)
        return;

    uint32_t insertion_rrpv;
    if (type == WRITEBACK) {
        insertion_rrpv = 3u;
    } else if (type == PREFETCH) {
        insertion_rrpv = 2u;
    } else if (demand && confidence >= 6u) {
        insertion_rrpv = 0u;
    } else if (demand && confidence >= 4u) {
        insertion_rrpv = 1u;
    } else if (demand && confidence >= 2u) {
        insertion_rrpv = 2u;
    } else if (is_srrip_leader(set)) {
        insertion_rrpv = 2u;
    } else if (is_brrip_leader(set)) {
        insertion_rrpv = brrip_insertion_rrpv();
    } else if (policy_selector < 512u) {
        insertion_rrpv = 2u;
    } else {
        insertion_rrpv = brrip_insertion_rrpv();
    }

    set_rrpv(set, way, insertion_rrpv);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}