#include "../inc/champsim_crc2.h"

#include <cstdint>

namespace {
static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;
static const uint32_t NUM_LINES = LLC_SETS * LLC_WAYS;
static const uint32_t NUM_PC_SIGS = 8;

// Packed metadata per line: 2-bit RRPV, 3-bit PC signature, one reuse bit,
// and one bit indicating that the line came from a demand fill. Total: 28 KiB.
static uint8_t rrpv_bits[(NUM_LINES * 2u + 7u) / 8u];
static uint8_t signature_bits[(NUM_LINES * 3u + 7u) / 8u];
static uint8_t reused_bits[(NUM_LINES + 7u) / 8u];
static uint8_t tracked_bits[(NUM_LINES + 7u) / 8u];
// Eight 2-bit reuse predictors, packed into two bytes.
static uint8_t pc_predictor_bits[(NUM_PC_SIGS * 2u + 7u) / 8u];
static uint16_t duel_selector;
static uint32_t brrip_counter;

inline uint32_t read_field(const uint8_t *array, uint32_t bit, uint32_t width)
{
    uint32_t value = 0;
    for (uint32_t i = 0; i < width; ++i) {
        const uint32_t pos = bit + i;
        value |= ((array[pos >> 3] >> (pos & 7u)) & 1u) << i;
    }
    return value;
}

inline void write_field(uint8_t *array, uint32_t bit, uint32_t width, uint32_t value)
{
    for (uint32_t i = 0; i < width; ++i) {
        const uint32_t pos = bit + i;
        const uint8_t mask = static_cast<uint8_t>(1u << (pos & 7u));
        if ((value >> i) & 1u)
            array[pos >> 3] |= mask;
        else
            array[pos >> 3] &= static_cast<uint8_t>(~mask);
    }
}

inline uint32_t line_index(uint32_t set, uint32_t way)
{
    return set * LLC_WAYS + way;
}

inline uint32_t get_rrpv(uint32_t line)
{
    return read_field(rrpv_bits, line * 2u, 2u);
}

inline void set_rrpv(uint32_t line, uint32_t value)
{
    write_field(rrpv_bits, line * 2u, 2u, value & 3u);
}

inline uint32_t get_signature(uint32_t line)
{
    return read_field(signature_bits, line * 3u, 3u);
}

inline void set_signature(uint32_t line, uint32_t value)
{
    write_field(signature_bits, line * 3u, 3u, value & 7u);
}

inline bool get_bit(const uint8_t *array, uint32_t index)
{
    return ((array[index >> 3] >> (index & 7u)) & 1u) != 0;
}

inline void set_bit(uint8_t *array, uint32_t index, bool value)
{
    const uint8_t mask = static_cast<uint8_t>(1u << (index & 7u));
    if (value)
        array[index >> 3] |= mask;
    else
        array[index >> 3] &= static_cast<uint8_t>(~mask);
}

inline uint32_t signature_for_pc(uint64_t pc)
{
    uint64_t x = pc >> 2;
    x ^= x >> 17;
    x *= 0x9E3779B97F4A7C15ULL;
    x ^= x >> 29;
    return static_cast<uint32_t>(x) & (NUM_PC_SIGS - 1u);
}

inline uint32_t get_prediction(uint32_t signature)
{
    return read_field(pc_predictor_bits, signature * 2u, 2u);
}

inline void train_prediction(uint32_t signature, bool reused)
{
    uint32_t value = get_prediction(signature);
    if (reused) {
        if (value < 3u)
            ++value;
    } else if (value > 0u) {
        --value;
    }
    write_field(pc_predictor_bits, signature * 2u, 2u, value);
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
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < sizeof(rrpv_bits); ++i)
        rrpv_bits[i] = 0;
    for (uint32_t i = 0; i < sizeof(signature_bits); ++i)
        signature_bits[i] = 0;
    for (uint32_t i = 0; i < sizeof(reused_bits); ++i)
        reused_bits[i] = 0;
    for (uint32_t i = 0; i < sizeof(tracked_bits); ++i)
        tracked_bits[i] = 0;

    // Weakly reuse-unlikely starting state.
    pc_predictor_bits[0] = 0x55;
    pc_predictor_bits[1] = 0x55;
    duel_selector = 512;
    brrip_counter = 0;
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

    // Keep sampled leader sets free of bypass decisions so their insertion
    // strategies remain comparable.
    if (!is_srrip_leader(set) && !is_brrip_leader(set) &&
        is_demand(type) && get_prediction(signature_for_pc(PC)) == 0u)
        return 16;

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint32_t line = line_index(set, way);
            if (current_set[way].valid && get_rrpv(line) == 3u)
                return way;
        }

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (!current_set[way].valid)
                continue;
            const uint32_t line = line_index(set, way);
            const uint32_t value = get_rrpv(line);
            if (value < 3u)
                set_rrpv(line, value + 1u);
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

    const uint32_t line = line_index(set, way);

    if (hit) {
        set_rrpv(line, 0u);
        if (is_demand(type) && get_bit(tracked_bits, line))
            set_bit(reused_bits, line, true);

        // Demand hits in sampled sets reward that set's insertion strategy.
        if (is_demand(type) && is_srrip_leader(set)) {
            if (duel_selector > 0u)
                --duel_selector;
        } else if (is_demand(type) && is_brrip_leader(set)) {
            if (duel_selector < 1023u)
                ++duel_selector;
        }
        return;
    }

    // On replacement, train the compact PC predictor from the evicted line's
    // observed reuse outcome before installing metadata for the incoming line.
    if (get_bit(tracked_bits, line))
        train_prediction(get_signature(line), get_bit(reused_bits, line));

    const bool demand = is_demand(type);
    const uint32_t signature = signature_for_pc(PC);
    uint32_t insertion_rrpv = 3u;

    if (demand) {
        if (is_srrip_leader(set)) {
            insertion_rrpv = 2u;
        } else if (is_brrip_leader(set)) {
            insertion_rrpv = ((brrip_counter++ & 31u) == 0u) ? 2u : 3u;
        } else {
            const uint32_t prediction = get_prediction(signature);
            if (prediction >= 3u) {
                insertion_rrpv = 1u;
            } else if (prediction == 2u) {
                insertion_rrpv = 2u;
            } else if (duel_selector < 512u) {
                insertion_rrpv = 2u;
            } else {
                insertion_rrpv = ((brrip_counter++ & 31u) == 0u) ? 2u : 3u;
            }
        }
    }

    set_rrpv(line, insertion_rrpv);
    set_signature(line, signature);
    set_bit(reused_bits, line, false);
    set_bit(tracked_bits, line, demand);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}