#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// Per-line metadata: 2-bit RRPV, 5-bit signature, and one reuse bit.
// Total is 30 KiB, plus a small signature predictor and selector.
static uint8_t packed_rrpv[LLC_SETS][4];
static uint8_t packed_sig[LLC_SETS][10];
static uint8_t reused_bits[LLC_SETS][2];
static uint8_t shct[31];
static uint16_t psel;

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
    const uint32_t bit = way * 5U;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7U;
    uint16_t pair = packed_sig[set][byte];
    if (byte + 1U < 10U)
        pair |= static_cast<uint16_t>(packed_sig[set][byte + 1U]) << 8;
    return (pair >> shift) & 31U;
}

static void SetSignature(uint32_t set, uint32_t way, uint32_t signature)
{
    const uint32_t bit = way * 5U;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7U;
    uint16_t pair = packed_sig[set][byte];
    if (byte + 1U < 10U)
        pair |= static_cast<uint16_t>(packed_sig[set][byte + 1U]) << 8;

    const uint16_t mask = static_cast<uint16_t>(31U << shift);
    pair = static_cast<uint16_t>((pair & static_cast<uint16_t>(~mask)) |
                                 ((signature & 31U) << shift));
    packed_sig[set][byte] = static_cast<uint8_t>(pair & 0xFFU);
    if (byte + 1U < 10U)
        packed_sig[set][byte + 1U] = static_cast<uint8_t>(pair >> 8);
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
    uint64_t mixed = (pc >> 2) ^ (pc >> 10) ^ (pc >> 17) ^ (pc >> 29);
    mixed *= 0x9E3779B97F4A7C15ULL;
    mixed ^= mixed >> 27;
    return static_cast<uint32_t>(mixed % 31U); // 31 is the untracked sentinel.
}

static bool IsDemand(uint32_t type)
{
    return type == 0U || type == 1U; // LOAD or RFO
}

static bool UseShip(uint32_t set)
{
    const uint32_t leader = set & 63U;
    if (leader < 32U)
        return true;                 // SHiP leader
    if (leader < 64U)
        return false;                // SRRIP leader
    return psel > 512U;              // Follower sets
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 4; ++i)
            packed_rrpv[set][i] = 0xFF; // Initial RRPV 3.
        for (uint32_t i = 0; i < 10; ++i)
            packed_sig[set][i] = 0xFF;  // Initial signature sentinel 31.
        reused_bits[set][0] = 0;
        reused_bits[set][1] = 0;
    }

    for (uint32_t i = 0; i < 31; ++i)
        shct[i] = 0; // Initially predict no reuse until evidence accumulates.
    psel = 512;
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

    if (way >= LLC_WAYS)
        return;

    if (hit) {
        if (GetSignature(set, way) != 31U)
            SetReused(set, way, true);
        SetRRPV(set, way, 0U);
        return;
    }

    // Train the reuse predictor from the line evicted by this fill.
    const uint32_t old_signature = GetSignature(set, way);
    if (old_signature != 31U) {
        if (WasReused(set, way)) {
            if (shct[old_signature] < 7U)
                ++shct[old_signature];
        } else if (shct[old_signature] > 0U) {
            --shct[old_signature];
        }
    }

    // Each demand fill in a leader set is a miss for that leader policy.
    // Move the selector toward the competing policy.
    if (IsDemand(type)) {
        const uint32_t leader = set & 63U;
        if (leader < 32U) {
            if (psel > 0U)
                --psel; // SHiP miss: favor SRRIP.
        } else if (leader < 64U) {
            if (psel < 1023U)
                ++psel; // SRRIP miss: favor SHiP.
        }
    }

    if (!IsDemand(type)) {
        // Keep prefetch and writeback lines easy to replace; do not train on them.
        SetRRPV(set, way, 3U);
        SetSignature(set, way, 31U);
        SetReused(set, way, false);
        return;
    }

    if (UseShip(set)) {
        const uint32_t signature = MakeSignature(PC);
        SetRRPV(set, way, shct[signature] >= 4U ? 0U : 3U);
        SetSignature(set, way, signature);
    } else {
        // SRRIP's long re-reference prediction value insertion.
        SetRRPV(set, way, 2U);
        SetSignature(set, way, MakeSignature(PC));
    }
    SetReused(set, way, false);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}