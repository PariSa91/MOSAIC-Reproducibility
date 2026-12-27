#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define WB_RETURN_PROTECTION 2

// Exactly 16 bytes per set: 4 bytes of resident signatures, 8 bytes of
// pending pair records, 3 bytes of pairwise counters, and 1 auxiliary byte.
static uint8_t resident_signature[LLC_SETS][4];
static uint32_t pending_pair[LLC_SETS][2];
static uint8_t pair_preference[LLC_SETS][3];
static uint8_t set_aux[LLC_SETS];

static uint32_t get_signature(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3U) * 2U;
    return (resident_signature[set][way >> 2] >> shift) & 3U;
}

static void set_signature(uint32_t set, uint32_t way, uint32_t signature)
{
    const uint32_t shift = (way & 3U) * 2U;
    uint8_t &byte = resident_signature[set][way >> 2];
    const uint8_t mask = static_cast<uint8_t>(3U << shift);
    byte = static_cast<uint8_t>((byte & static_cast<uint8_t>(~mask)) |
                                ((signature & 3U) << shift));
}

static uint32_t address_fingerprint(uint64_t byte_address)
{
    const uint64_t line = byte_address >> 6;
    uint64_t x = line >> 11;
    x ^= x >> 17;
    x ^= x >> 9;
    x *= 0x9e3779b97f4a7c15ULL;
    x ^= x >> 29;
    return static_cast<uint32_t>(x & 0x0fffU);
}

static uint32_t pair_index(uint32_t a, uint32_t b)
{
    if (a > b) {
        const uint32_t t = a;
        a = b;
        b = t;
    }
    if (a == 0U) return b - 1U;
    if (a == 1U) return b + 1U;
    return 5U;
}

// channel 0 is demand and channel 1 is writeback. The 2-bit counter is
// initialized to 1 (neutral); supporting the lower-numbered class increments it.
static uint32_t get_pair_counter(uint32_t set, uint32_t a, uint32_t b,
                                 uint32_t channel)
{
    const uint32_t pair = pair_index(a, b);
    const uint32_t bit = pair * 4U + channel * 2U;
    return (pair_preference[set][bit >> 3] >> (bit & 7U)) & 3U;
}

static void set_pair_counter(uint32_t set, uint32_t a, uint32_t b,
                             uint32_t channel, uint32_t value)
{
    const uint32_t pair = pair_index(a, b);
    const uint32_t bit = pair * 4U + channel * 2U;
    const uint32_t shift = bit & 7U;
    uint8_t &byte = pair_preference[set][bit >> 3];
    const uint8_t mask = static_cast<uint8_t>(3U << shift);
    byte = static_cast<uint8_t>((byte & static_cast<uint8_t>(~mask)) |
                                ((value & 3U) << shift));
}

static int32_t pair_balance(uint32_t set, uint32_t a, uint32_t b,
                            uint32_t channel)
{
    return static_cast<int32_t>(get_pair_counter(set, a, b, channel)) - 1;
}

static void train_pair(uint32_t set, uint32_t victim_sig, uint32_t alt_sig,
                       uint32_t returned_sig, uint32_t channel)
{
    if (victim_sig == alt_sig)
        return;

    uint32_t low = victim_sig;
    uint32_t high = alt_sig;
    if (low > high) {
        const uint32_t t = low;
        low = high;
        high = t;
    }

    uint32_t value = get_pair_counter(set, low, high, channel);
    if (returned_sig == low) {
        if (value < 3U)
            ++value;
    } else {
        if (value > 0U)
            --value;
    }
    set_pair_counter(set, low, high, channel, value);
}

static int32_t class_score(uint32_t set, uint32_t signature,
                           const uint32_t signatures[LLC_WAYS],
                           uint32_t excluded_way)
{
    int32_t score = 0;
    uint32_t evidence = 0;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (way == excluded_way)
            continue;
        const uint32_t other = signatures[way];
        if (other == signature)
            continue;

        int32_t demand = pair_balance(set, signature, other, 0U);
        int32_t writeback = pair_balance(set, signature, other, 1U);
        if (signature > other) {
            demand = -demand;
            writeback = -writeback;
        }
        score += demand + writeback;

        evidence += static_cast<uint32_t>(demand < 0 ? -demand : demand);
        evidence += static_cast<uint32_t>(writeback < 0 ? -writeback : writeback);
    }

    const uint32_t wb_returns = (set_aux[set] >> 4) & 0x0fU;
    if (evidence < 2U && (wb_returns & (1U << signature)))
        score += WB_RETURN_PROTECTION;

    return score;
}

static void resolve_pending(uint32_t set, uint64_t paddr, uint32_t type)
{
    uint32_t channel;
    if (type == 0U || type == 1U)
        channel = 0U;
    else if (type == 3U)
        channel = 1U;
    else
        return;

    const uint32_t fp = address_fingerprint(paddr);
    for (uint32_t slot = 0; slot < 2U; ++slot) {
        uint32_t &record = pending_pair[set][slot];
        if ((record & 0x80000000U) == 0U)
            continue;

        const uint32_t fp_victim = (record >> 12) & 0x0fffU;
        const uint32_t fp_alt = record & 0x0fffU;
        const uint32_t victim_sig = (record >> 26) & 3U;
        const uint32_t alt_sig = (record >> 24) & 3U;
        uint32_t matched_bit = 0U;
        uint32_t returned_sig = 0U;

        if (fp == fp_victim && (record & 0x10000000U) == 0U) {
            matched_bit = 0x10000000U;
            returned_sig = victim_sig;
        } else if (fp == fp_alt && (record & 0x20000000U) == 0U) {
            matched_bit = 0x20000000U;
            returned_sig = alt_sig;
        }

        if (matched_bit == 0U)
            continue;

        train_pair(set, victim_sig, alt_sig, returned_sig, channel);
        if (channel == 1U)
            set_aux[set] = static_cast<uint8_t>(set_aux[set] |
                                                (1U << (4U + returned_sig)));

        record |= matched_bit;
        if ((record & 0x30000000U) == 0x30000000U)
            record = 0U;
    }
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 4U; ++i)
            resident_signature[set][i] = 0U;
        pending_pair[set][0] = 0U;
        pending_pair[set][1] = 0U;
        // Each 2-bit counter starts at 1, the neutral state.
        pair_preference[set][0] = 0x55U;
        pair_preference[set][1] = 0x55U;
        pair_preference[set][2] = 0x55U;
        set_aux[set] = 0U;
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

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    uint32_t signatures[LLC_WAYS];
    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        signatures[way] = get_signature(set, way);

    const uint32_t start = set_aux[set] & 0x0fU;
    uint32_t victim = start;
    int32_t lowest_score = 0x7fffffff;
    for (uint32_t step = 0; step < LLC_WAYS; ++step) {
        const uint32_t way = (start + step) & 15U;
        const int32_t score = class_score(set, signatures[way], signatures, way);
        if (score < lowest_score) {
            lowest_score = score;
            victim = way;
        }
    }

    // Record a comparison against the strongest differently classified
    // retained alternative. Unresolved overwritten records are simply dropped.
    const uint32_t victim_sig = signatures[victim];
    uint32_t alternative = LLC_WAYS;
    int32_t highest_score = -0x7fffffff;
    for (uint32_t step = 0; step < LLC_WAYS; ++step) {
        const uint32_t way = (start + step) & 15U;
        if (way == victim || signatures[way] == victim_sig)
            continue;
        const int32_t score = class_score(set, signatures[way], signatures, way);
        if (score > highest_score) {
            highest_score = score;
            alternative = way;
        }
    }

    const uint32_t cursor = set_aux[set] & 0x0fU;
    if (alternative < LLC_WAYS) {
        const uint32_t victim_fp = address_fingerprint(current_set[victim].full_addr);
        const uint32_t alt_fp = address_fingerprint(current_set[alternative].full_addr);
        if (victim_fp != alt_fp) {
            const uint32_t slot = cursor & 1U;
            pending_pair[set][slot] = 0x80000000U |
                                      (victim_sig << 26) |
                                      (signatures[alternative] << 24) |
                                      (victim_fp << 12) | alt_fp;
        }
    }

    set_aux[set] = static_cast<uint8_t>((set_aux[set] & 0xf0U) |
                                        ((cursor + 1U) & 0x0fU));
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;
    if (set >= LLC_SETS)
        set %= LLC_SETS;

    if (!hit)
        resolve_pending(set, paddr, type);

    if (way >= LLC_WAYS)
        return;

    uint32_t signature = hit ? get_signature(set, way) : 0U;
    if (type == 0U || type == 1U)
        signature |= 1U;
    else if (type == 3U)
        signature |= 2U;
    set_signature(set, way, signature);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}