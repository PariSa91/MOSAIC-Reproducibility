#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048U
#define LLC_WAYS 16U
#define LLC_LINES (LLC_SETS * LLC_WAYS)
#define META_BITS 7U
#define META_BYTES ((LLC_LINES * META_BITS) / 8U)

// Per line: RRPV[1:0], signature[5:2], and reused[6].
static uint8_t packed_meta[META_BYTES];
// Two-bit reuse predictors for signatures 1 through 15; signature zero is reserved.
static uint32_t signature_counters;
static uint32_t psel;
static uint32_t random_state;

static uint32_t read_meta(uint32_t index)
{
    const uint32_t start = index * META_BITS;
    uint32_t value = 0;
    for (uint32_t bit = 0; bit < META_BITS; ++bit) {
        const uint32_t pos = start + bit;
        value |= ((packed_meta[pos >> 3] >> (pos & 7U)) & 1U) << bit;
    }
    return value;
}

static void write_meta(uint32_t index, uint32_t value)
{
    const uint32_t start = index * META_BITS;
    for (uint32_t bit = 0; bit < META_BITS; ++bit) {
        const uint32_t pos = start + bit;
        const uint8_t mask = static_cast<uint8_t>(1U << (pos & 7U));
        if ((value >> bit) & 1U)
            packed_meta[pos >> 3] |= mask;
        else
            packed_meta[pos >> 3] &= static_cast<uint8_t>(~mask);
    }
}

static uint32_t line_index(uint32_t set, uint32_t way)
{
    return set * LLC_WAYS + way;
}

static uint32_t get_rrpv(uint32_t set, uint32_t way)
{
    return read_meta(line_index(set, way)) & 3U;
}

static void set_rrpv(uint32_t set, uint32_t way, uint32_t rrpv)
{
    const uint32_t index = line_index(set, way);
    uint32_t state = read_meta(index);
    state = (state & ~3U) | (rrpv & 3U);
    write_meta(index, state);
}

static uint32_t make_signature(uint64_t PC, uint32_t type)
{
    uint64_t value = PC ^ (PC >> 9) ^ (PC >> 19) ^ (PC >> 31);
    value ^= static_cast<uint64_t>(type + 1U) * 0x9E3779B97F4A7C15ULL;
    value ^= value >> 27;
    return 1U + (static_cast<uint32_t>(value) % 15U);
}

// One sampled set of each policy per 64-set group; all other sets are followers.
static uint32_t leader_kind(uint32_t set)
{
    const uint32_t slot = set & 63U;
    if (slot == 0U)
        return 1U; // SHiP-style leader
    if (slot == 1U)
        return 2U; // BRRIP leader
    return 0U;
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < META_BYTES; ++i)
        packed_meta[i] = 0;

    // Weakly predict no reuse until eviction outcomes provide evidence.
    signature_counters = 0x55555554U;
    psel = 512U;
    random_state = 0x9E3779B9U;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            if (get_rrpv(set, way) == 3U)
                return way;

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint32_t rrpv = get_rrpv(set, way);
            if (rrpv < 3U)
                set_rrpv(set, way, rrpv + 1U);
        }
    }
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    if (way >= LLC_WAYS)
        return;

    const uint32_t index = line_index(set, way);
    uint32_t state = read_meta(index);

    if (hit) {
        state |= 1U << 6;
        state &= ~3U;
        write_meta(index, state);
        return;
    }

    const uint32_t old_sig = (state >> 2) & 15U;
    const bool replacing_recorded_line = (old_sig != 0U);

    if (replacing_recorded_line) {
        const uint32_t shift = 2U * old_sig;
        uint32_t counter = (signature_counters >> shift) & 3U;
        if (state & (1U << 6)) {
            if (counter < 3U)
                ++counter;
        } else if (counter > 0U) {
            --counter;
        }
        signature_counters = (signature_counters & ~(3U << shift)) | (counter << shift);

        const uint32_t leader = leader_kind(set);
        if (leader == 1U) {
            if (psel > 0U)
                --psel; // An SHiP-leader eviction favors BRRIP.
        } else if (leader == 2U) {
            if (psel < 1023U)
                ++psel; // A BRRIP-leader eviction favors SHiP.
        }
    }

    uint32_t policy = leader_kind(set);
    if (policy == 0U)
        policy = (psel >= 512U) ? 1U : 2U;

    const uint32_t sig = make_signature(PC, type);
    uint32_t insertion_rrpv;
    if (policy == 1U) {
        const uint32_t prediction = (signature_counters >> (2U * sig)) & 3U;
        insertion_rrpv = (prediction >= 2U) ? 2U : 3U;
    } else {
        random_state = random_state * 1664525U + 1013904223U;
        insertion_rrpv = ((random_state & 31U) == 0U) ? 2U : 3U;
    }

    // Keep prefetches and writebacks at low priority, but always admit them.
    if (type == 2U || type == 3U)
        insertion_rrpv = 3U;

    state = insertion_rrpv | (sig << 2); // New line has not yet been reused.
    write_meta(index, state);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}