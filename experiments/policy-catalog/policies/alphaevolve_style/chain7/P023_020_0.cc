#include "../inc/champsim_crc2.h"

#include <cstdint>

namespace {
static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;

// Packed metadata: 2-bit RRPV and 4-bit signature plus 1 reuse bit per line;
// 2-bit predictor counters. Total: 28,736 bytes, below the 32 KiB budget.
static uint8_t rrpv_bits[(LLC_SETS * LLC_WAYS) / 4];
static uint8_t signature_bits[(LLC_SETS * LLC_WAYS) / 2];
static uint8_t reused_bits[(LLC_SETS * LLC_WAYS) / 8];
static uint8_t predictor_bits[256 / 4];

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

inline uint32_t get_signature(uint32_t set, uint32_t way)
{
    const uint32_t line = line_index(set, way);
    const uint32_t shift = (line & 1u) * 4u;
    return (signature_bits[line >> 1] >> shift) & 0xFu;
}

inline void set_signature(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t line = line_index(set, way);
    const uint32_t shift = (line & 1u) * 4u;
    const uint8_t mask = static_cast<uint8_t>(0xFu << shift);
    signature_bits[line >> 1] = static_cast<uint8_t>(
        (signature_bits[line >> 1] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 0xFu) << shift));
}

inline bool was_reused(uint32_t set, uint32_t way)
{
    const uint32_t line = line_index(set, way);
    return ((reused_bits[line >> 3] >> (line & 7u)) & 1u) != 0;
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

inline uint32_t pc_signature(uint64_t pc)
{
    uint64_t value = pc >> 2;
    value ^= value >> 17;
    value *= 0x9E3779B97F4A7C15ULL;
    value ^= value >> 29;
    value *= 0xBF58476D1CE4E5B9ULL;
    value ^= value >> 31;
    // Signature 15 is reserved to mark an unused line.
    return static_cast<uint32_t>(value % 15u);
}

inline uint32_t predictor_index(uint32_t signature, uint32_t set)
{
    return ((signature & 0xFu) << 4) | (set & 0xFu);
}

inline uint32_t get_predictor(uint32_t index)
{
    return (predictor_bits[index >> 2] >> ((index & 3u) * 2u)) & 3u;
}

inline void set_predictor(uint32_t index, uint32_t value)
{
    const uint32_t shift = (index & 3u) * 2u;
    const uint8_t mask = static_cast<uint8_t>(3u << shift);
    predictor_bits[index >> 2] = static_cast<uint8_t>(
        (predictor_bits[index >> 2] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 3u) << shift));
}

inline bool is_demand(uint32_t type)
{
    return type == LOAD || type == RFO;
}

inline bool exploratory_admission(uint64_t pc, uint64_t paddr, uint32_t set)
{
    uint64_t value = (paddr >> 6) ^ (pc >> 2) ^
                     (static_cast<uint64_t>(set) * 0x9E3779B97F4A7C15ULL);
    value ^= value >> 23;
    value *= 0x2127599BF4325C37ULL;
    value ^= value >> 47;
    return (value & 7u) == 0u;
}
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < sizeof(rrpv_bits); ++i)
        rrpv_bits[i] = 0xFF;
    for (uint32_t i = 0; i < sizeof(signature_bits); ++i)
        signature_bits[i] = 0xFF;
    for (uint32_t i = 0; i < sizeof(reused_bits); ++i)
        reused_bits[i] = 0;
    // Weakly reuse-unlikely initialization.
    for (uint32_t i = 0; i < sizeof(predictor_bits); ++i)
        predictor_bits[i] = 0x55;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const uint32_t sig = pc_signature(PC);
    const uint32_t confidence = get_predictor(predictor_index(sig, set));

    // Bypass only poorly predicted demand traffic, with occasional admission
    // to retain a chance to discover changes in a stream's reuse behavior.
    if (is_demand(type) && confidence == 0u &&
        !exploratory_admission(PC, paddr, set))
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

    if (way >= LLC_WAYS)
        return;

    if (hit) {
        set_rrpv(set, way, 0u);
        set_reused(set, way, true);
        return;
    }

    // A fill replacing a tracked line trains the predictor on whether that
    // line received a subsequent hit. Signature 15 denotes an unused way.
    const uint32_t old_signature = get_signature(set, way);
    if (old_signature != 15u) {
        const uint32_t index = predictor_index(old_signature, set);
        uint32_t confidence = get_predictor(index);
        if (was_reused(set, way)) {
            if (confidence < 3u)
                ++confidence;
        } else if (confidence > 0u) {
            --confidence;
        }
        set_predictor(index, confidence);
    }

    const uint32_t sig = pc_signature(PC);
    const uint32_t confidence = get_predictor(predictor_index(sig, set));
    uint32_t insertion_rrpv;

    if (type == WRITEBACK || type == PREFETCH) {
        insertion_rrpv = 3u;
    } else if (confidence == 0u) {
        insertion_rrpv = 3u;
    } else if (confidence == 1u) {
        insertion_rrpv = 2u;
    } else if (confidence == 2u) {
        insertion_rrpv = 1u;
    } else {
        insertion_rrpv = 0u;
    }

    set_signature(set, way, sig);
    set_reused(set, way, false);
    set_rrpv(set, way, insertion_rrpv);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}