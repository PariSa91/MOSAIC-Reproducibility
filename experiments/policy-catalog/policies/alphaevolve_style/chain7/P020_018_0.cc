#include "../inc/champsim_crc2.h"

#include <cstdint>

namespace {
static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;
static const uint32_t PC_COUNTERS = 4096;
static const uint32_t SAMPLE_STRIDE = 4;
static const uint16_t NO_SIGNATURE = 0xFFFFu;

// Metadata totals 29,696 bytes: 8 KiB RRPVs, 4 KiB reuse bits,
// 16 KiB sampled signatures, and 1 KiB of two-bit PC counters.
static uint8_t rrpv_bits[(LLC_SETS * LLC_WAYS) / 4];
static uint8_t reused_bits[(LLC_SETS * LLC_WAYS) / 8];
static uint16_t sampled_signature[(LLC_SETS / SAMPLE_STRIDE) * LLC_WAYS];
static uint8_t pc_counter_bits[PC_COUNTERS / 4];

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

inline bool was_reused(uint32_t set, uint32_t way)
{
    const uint32_t line = line_index(set, way);
    return ((reused_bits[line >> 3] >> (line & 7u)) & 1u) != 0u;
}

inline void set_reused(uint32_t set, uint32_t way, bool value)
{
    const uint32_t line = line_index(set, way);
    const uint32_t shift = line & 7u;
    const uint8_t mask = static_cast<uint8_t>(1u << shift);
    if (value)
        reused_bits[line >> 3] |= mask;
    else
        reused_bits[line >> 3] &= static_cast<uint8_t>(~mask);
}

inline uint32_t sample_index(uint32_t set, uint32_t way)
{
    return (set / SAMPLE_STRIDE) * LLC_WAYS + way;
}

inline uint32_t pc_signature(uint64_t pc)
{
    uint64_t sig = pc >> 2;
    sig ^= sig >> 17;
    sig *= 0x9E3779B97F4A7C15ULL;
    sig ^= sig >> 29;
    sig *= 0xBF58476D1CE4E5B9ULL;
    sig ^= sig >> 31;
    uint32_t result = static_cast<uint32_t>(sig) & (PC_COUNTERS - 1u);
    // Reserve the all-ones value for non-demand sampled lines.
    if (result == PC_COUNTERS - 1u)
        result = PC_COUNTERS - 2u;
    return result;
}

inline uint32_t get_pc_counter(uint32_t index)
{
    return (pc_counter_bits[index >> 2] >> ((index & 3u) * 2u)) & 3u;
}

inline void set_pc_counter(uint32_t index, uint32_t value)
{
    const uint32_t shift = (index & 3u) * 2u;
    const uint8_t mask = static_cast<uint8_t>(3u << shift);
    pc_counter_bits[index >> 2] = static_cast<uint8_t>(
        (pc_counter_bits[index >> 2] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 3u) << shift));
}

inline void train_signature(uint32_t signature, bool reused)
{
    if (signature == NO_SIGNATURE || signature >= PC_COUNTERS)
        return;

    uint32_t counter = get_pc_counter(signature);
    if (reused) {
        if (counter < 3u)
            ++counter;
    } else if (counter > 0u) {
        --counter;
    }
    set_pc_counter(signature, counter);
}

inline bool is_demand(uint32_t type)
{
    return type == LOAD || type == RFO;
}
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < sizeof(rrpv_bits); ++i)
        rrpv_bits[i] = 0xFFu;

    for (uint32_t i = 0; i < sizeof(reused_bits); ++i)
        reused_bits[i] = 0u;

    for (uint32_t i = 0; i < sizeof(sampled_signature) / sizeof(sampled_signature[0]); ++i)
        sampled_signature[i] = NO_SIGNATURE;

    // Start weakly reuse-unlikely, without bypassing a new PC immediately.
    for (uint32_t i = 0; i < sizeof(pc_counter_bits); ++i)
        pc_counter_bits[i] = 0x55u;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)paddr;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    // Only low-confidence demand streams may bypass. Keep all writebacks and
    // prefetches, as well as accesses in the other classes, in the LLC.
    if (is_demand(type) && get_pc_counter(pc_signature(PC)) == 0u)
        return 16u;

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

    const bool demand = is_demand(type);
    const uint32_t signature = pc_signature(PC);

    if (hit) {
        if (way < LLC_WAYS) {
            set_rrpv(set, way, 0u);
            if (demand && (set % SAMPLE_STRIDE) == 0u)
                set_reused(set, way, true);
        }
        return;
    }

    // A bypassed demand miss supplies negative evidence for its PC.
    if (way >= LLC_WAYS) {
        if (demand)
            train_signature(signature, false);
        return;
    }

    // Sampled lines train the predictor when evicted, based on whether they
    // recorded a demand hit during their residency.
    const bool sampled = (set % SAMPLE_STRIDE) == 0u;
    if (sampled) {
        const uint32_t slot = sample_index(set, way);
        train_signature(sampled_signature[slot], was_reused(set, way));
    }

    uint32_t insertion_rrpv;
    if (type == PREFETCH) {
        insertion_rrpv = 3u;
    } else if (type == WRITEBACK) {
        insertion_rrpv = 2u;
    } else {
        const uint32_t confidence = get_pc_counter(signature);
        insertion_rrpv = (confidence >= 2u) ? 1u : ((confidence == 1u) ? 2u : 3u);
    }

    set_rrpv(set, way, insertion_rrpv);
    set_reused(set, way, false);

    if (sampled) {
        const uint32_t slot = sample_index(set, way);
        sampled_signature[slot] = demand ? static_cast<uint16_t>(signature) : NO_SIGNATURE;
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}