#include "../inc/champsim_crc2.h"

#include <cstdint>

namespace {
static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;
static const uint32_t SAMPLE_STRIDE = 4;
static const uint32_t SAMPLE_SETS = LLC_SETS / SAMPLE_STRIDE;
static const uint32_t SAMPLE_LINES = SAMPLE_SETS * LLC_WAYS;
static const uint32_t SHCT_ENTRIES = 1024;

// Two-bit RRPV for every LLC line: 8 KiB.
static uint8_t rrpv_bits[(LLC_SETS * LLC_WAYS) / 4];
// Sampled lines keep a 10-bit PC signature and two status bits: 18 KiB total.
static uint16_t sampled_signature[SAMPLE_LINES];
static uint8_t sampled_flags[SAMPLE_LINES / 4];
// Two-bit signature history counters: 256 bytes.
static uint8_t shct_bits[SHCT_ENTRIES / 4];

inline uint32_t get_rrpv(uint32_t set, uint32_t way)
{
    const uint32_t line = set * LLC_WAYS + way;
    const uint32_t shift = (line & 3u) * 2u;
    return (rrpv_bits[line >> 2] >> shift) & 3u;
}

inline void set_rrpv(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t line = set * LLC_WAYS + way;
    const uint32_t shift = (line & 3u) * 2u;
    const uint8_t mask = static_cast<uint8_t>(3u << shift);
    rrpv_bits[line >> 2] = static_cast<uint8_t>(
        (rrpv_bits[line >> 2] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 3u) << shift));
}

inline bool is_sampled_set(uint32_t set)
{
    return (set & (SAMPLE_STRIDE - 1u)) == 0u;
}

inline uint32_t sampled_index(uint32_t set, uint32_t way)
{
    return (set / SAMPLE_STRIDE) * LLC_WAYS + way;
}

inline uint32_t get_flags(uint32_t index)
{
    return (sampled_flags[index >> 2] >> ((index & 3u) * 2u)) & 3u;
}

inline void set_flags(uint32_t index, uint32_t value)
{
    const uint32_t shift = (index & 3u) * 2u;
    const uint8_t mask = static_cast<uint8_t>(3u << shift);
    sampled_flags[index >> 2] = static_cast<uint8_t>(
        (sampled_flags[index >> 2] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 3u) << shift));
}

inline uint32_t get_shct(uint32_t index)
{
    return (shct_bits[index >> 2] >> ((index & 3u) * 2u)) & 3u;
}

inline void set_shct(uint32_t index, uint32_t value)
{
    const uint32_t shift = (index & 3u) * 2u;
    const uint8_t mask = static_cast<uint8_t>(3u << shift);
    shct_bits[index >> 2] = static_cast<uint8_t>(
        (shct_bits[index >> 2] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 3u) << shift));
}

inline uint32_t pc_signature(uint64_t pc)
{
    uint64_t x = pc >> 2;
    x ^= x >> 17;
    x *= 0x9E3779B97F4A7C15ULL;
    x ^= x >> 29;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 31;
    return static_cast<uint32_t>(x) & (SHCT_ENTRIES - 1u);
}

inline bool is_demand(uint32_t type)
{
    return type == LOAD || type == RFO;
}
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < sizeof(rrpv_bits); ++i)
        rrpv_bits[i] = 0xFF;

    for (uint32_t i = 0; i < SAMPLE_LINES; ++i)
        sampled_signature[i] = 0;

    for (uint32_t i = 0; i < sizeof(sampled_flags); ++i)
        sampled_flags[i] = 0;

    // Start neutral: a signature needs observed eviction evidence to gain
    // strong protection or become eligible for bypass.
    for (uint32_t i = 0; i < sizeof(shct_bits); ++i)
        shct_bits[i] = 0x55;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)paddr;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    // Do not bypass writebacks or prefetches. Keep sampled sets as unbiased
    // training sets so even strongly negative signatures continue to be tested.
    if (is_demand(type) && !is_sampled_set(set) &&
        get_shct(pc_signature(PC)) == 0u)
        return LLC_WAYS;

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

    if (way >= LLC_WAYS)
        return;

    const bool sampled = is_sampled_set(set);
    const uint32_t index = sampled ? sampled_index(set, way) : 0u;

    if (hit) {
        set_rrpv(set, way, 0u);
        if (sampled && is_demand(type)) {
            const uint32_t flags = get_flags(index);
            if (flags & 1u)
                set_flags(index, flags | 2u);
        }
        return;
    }

    // On sampled-set eviction, train from the previous resident's recorded
    // demand signature and whether it received a demand hit while resident.
    if (sampled) {
        const uint32_t old_flags = get_flags(index);
        if (old_flags & 1u) {
            const uint32_t old_sig = sampled_signature[index] & (SHCT_ENTRIES - 1u);
            uint32_t counter = get_shct(old_sig);
            if (old_flags & 2u) {
                if (counter < 3u)
                    ++counter;
            } else if (counter > 0u) {
                --counter;
            }
            set_shct(old_sig, counter);
        }
    }

    const uint32_t signature = pc_signature(PC);
    const uint32_t prediction = get_shct(signature);
    uint32_t insertion_rrpv;

    if (type == WRITEBACK || type == PREFETCH) {
        insertion_rrpv = 3u;
    } else if (prediction == 3u) {
        insertion_rrpv = 0u;
    } else if (prediction == 2u) {
        insertion_rrpv = 1u;
    } else if (prediction == 1u) {
        insertion_rrpv = 2u;
    } else {
        insertion_rrpv = 3u;
    }
    set_rrpv(set, way, insertion_rrpv);

    if (sampled) {
        sampled_signature[index] = static_cast<uint16_t>(signature);
        // Track only demand fills. The reuse bit is set by a later demand hit.
        set_flags(index, is_demand(type) ? 1u : 0u);
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}