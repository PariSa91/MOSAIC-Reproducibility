#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// Per-line metadata: 2-bit RRPV, 4-bit signature, and 1 reuse bit.
// This uses 28 KiB; the predictor and selectors fit within the remaining budget.
static uint8_t packed_rrpv[LLC_SETS][4];
static uint8_t packed_sig[LLC_SETS][8];
static uint8_t reused_bits[LLC_SETS][2];
static uint8_t shct[15];

// Recent demand-fill counts for SHiP, SRRIP, and BIP leader sets.
static uint16_t policy_misses[3];
static uint64_t demand_fill_clock;
static uint32_t bip_counter;

static uint32_t GetRRPV(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3U) * 2U;
    return (packed_rrpv[set][way >> 2] >> shift) & 3U;
}

static void SetRRPV(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t byte = way >> 2;
    const uint32_t shift = (way & 3U) * 2U;
    const uint8_t mask = static_cast<uint8_t>(3U << shift);
    packed_rrpv[set][byte] = static_cast<uint8_t>(
        (packed_rrpv[set][byte] & static_cast<uint8_t>(~mask)) |
        ((value & 3U) << shift));
}

static uint32_t GetSignature(uint32_t set, uint32_t way)
{
    return (packed_sig[set][way >> 1] >> ((way & 1U) * 4U)) & 15U;
}

static void SetSignature(uint32_t set, uint32_t way, uint32_t signature)
{
    const uint32_t byte = way >> 1;
    const uint32_t shift = (way & 1U) * 4U;
    const uint8_t mask = static_cast<uint8_t>(15U << shift);
    packed_sig[set][byte] = static_cast<uint8_t>(
        (packed_sig[set][byte] & static_cast<uint8_t>(~mask)) |
        ((signature & 15U) << shift));
}

static bool WasReused(uint32_t set, uint32_t way)
{
    return ((reused_bits[set][way >> 3] >> (way & 7U)) & 1U) != 0;
}

static void SetReused(uint32_t set, uint32_t way, bool value)
{
    const uint32_t byte = way >> 3;
    const uint8_t mask = static_cast<uint8_t>(1U << (way & 7U));
    if (value)
        reused_bits[set][byte] |= mask;
    else
        reused_bits[set][byte] &= static_cast<uint8_t>(~mask);
}

static uint32_t MakeSignature(uint64_t pc)
{
    const uint64_t mixed = (pc >> 2) ^ (pc >> 9) ^ (pc >> 17) ^ (pc >> 31);
    return static_cast<uint32_t>(mixed % 15U); // 15 is the untracked sentinel.
}

static bool IsDemand(uint32_t type)
{
    return type == 0U || type == 1U; // LOAD or RFO
}

static uint32_t LeaderPolicy(uint32_t set)
{
    // 32 sets per fixed policy group; the remaining sets are followers.
    const uint32_t group = set & 127U;
    if (group < 32U)
        return 0U; // SHiP
    if (group < 64U)
        return 1U; // SRRIP
    if (group < 96U)
        return 2U; // BIP
    return 3U;     // follower
}

static uint32_t BestPolicy()
{
    // Ties prefer SRRIP, a conservative middle ground.
    if (policy_misses[1] <= policy_misses[0] &&
        policy_misses[1] <= policy_misses[2])
        return 1U;
    if (policy_misses[0] <= policy_misses[2])
        return 0U;
    return 2U;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 4; ++i)
            packed_rrpv[set][i] = 0xFF; // Initial RRPV 3.
        for (uint32_t i = 0; i < 8; ++i)
            packed_sig[set][i] = 0xFF; // Signature sentinel 15.
        reused_bits[set][0] = 0;
        reused_bits[set][1] = 0;
    }

    for (uint32_t i = 0; i < 15; ++i)
        shct[i] = 1; // 2-bit, weakly non-reuse-biased counters.

    for (uint32_t i = 0; i < 3; ++i)
        policy_misses[i] = 0;
    demand_fill_clock = 0;
    bip_counter = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;
    set %= LLC_SETS;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            if (GetRRPV(set, way) == 3U)
                return way;

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint32_t rrpv = GetRRPV(set, way);
            if (rrpv < 3U)
                SetRRPV(set, way, rrpv + 1U);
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
    set %= LLC_SETS;

    // This policy does not bypass; safely ignore any bypass notification.
    if (way >= LLC_WAYS)
        return;

    if (hit) {
        if (IsDemand(type) && GetSignature(set, way) != 15U)
            SetReused(set, way, true);
        SetRRPV(set, way, 0U);
        return;
    }

    // Learn the evicted line's reuse outcome before installing new metadata.
    const uint32_t old_signature = GetSignature(set, way);
    if (old_signature != 15U) {
        if (WasReused(set, way)) {
            if (shct[old_signature] < 3U)
                ++shct[old_signature];
        } else if (shct[old_signature] > 0U) {
            --shct[old_signature];
        }
    }

    uint32_t policy = LeaderPolicy(set);
    if (IsDemand(type)) {
        if (policy < 3U && policy_misses[policy] < 65535U)
            ++policy_misses[policy];

        ++demand_fill_clock;
        if ((demand_fill_clock & 1023U) == 0U) {
            policy_misses[0] >>= 1;
            policy_misses[1] >>= 1;
            policy_misses[2] >>= 1;
        }

        if (policy == 3U)
            policy = BestPolicy();
    }

    if (!IsDemand(type)) {
        // Prefetches and writebacks are easy eviction candidates and do not
        // train the PC-signature predictor.
        SetRRPV(set, way, 3U);
        SetSignature(set, way, 15U);
        SetReused(set, way, false);
        return;
    }

    if (policy == 0U) { // SHiP insertion
        const uint32_t signature = MakeSignature(PC);
        const uint8_t confidence = shct[signature];
        SetRRPV(set, way, confidence == 3U ? 0U :
                            (confidence == 2U ? 2U : 3U));
        SetSignature(set, way, signature);
        SetReused(set, way, false);
    } else if (policy == 2U) { // Bimodal insertion policy
        const bool insert_mru = ((bip_counter++ & 31U) == 0U);
        SetRRPV(set, way, insert_mru ? 0U : 3U);
        SetSignature(set, way, MakeSignature(PC));
        SetReused(set, way, false);
    } else { // SRRIP insertion
        SetRRPV(set, way, 2U);
        SetSignature(set, way, MakeSignature(PC));
        SetReused(set, way, false);
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}