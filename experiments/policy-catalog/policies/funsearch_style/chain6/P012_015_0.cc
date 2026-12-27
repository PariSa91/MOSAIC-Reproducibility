#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// Per-line metadata: 2-bit RRPV (8 KiB), 4-bit signature (16 KiB),
// and one reuse bit (4 KiB): 28 KiB total. Small predictor/selector state
// keeps the total below the 32 KiB budget.
static uint8_t packed_rrpv[LLC_SETS][4];
static uint8_t packed_sig[LLC_SETS][8];
static uint8_t reused_bits[LLC_SETS][2];
static uint8_t shct[15];
static uint16_t psel;
static uint32_t brrip_counter;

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
    const uint8_t byte = packed_sig[set][way >> 1];
    const uint32_t shift = (way & 1U) * 4U;
    return (byte >> shift) & 15U;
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
    const uint64_t mixed = (pc >> 2) ^ (pc >> 9) ^ (pc >> 16) ^
                           (pc >> 23) ^ (pc >> 31);
    return static_cast<uint32_t>(mixed % 15U); // 15 is the untracked sentinel.
}

static bool IsDemand(uint32_t type)
{
    return type == 0U || type == 1U; // LOAD or RFO
}

static void TrainSelector(uint32_t set, bool reused)
{
    const uint32_t leader = set & 63U;

    // Leader 0 runs SHiP; leader 1 runs BRRIP. Reuse rewards the policy
    // that retained the line; an eviction without reuse favors its rival.
    if (leader == 0U) {
        if (reused) {
            if (psel < 1023U)
                ++psel;
        } else if (psel > 0U) {
            --psel;
        }
    } else if (leader == 1U) {
        if (reused) {
            if (psel > 0U)
                --psel;
        } else if (psel < 1023U) {
            ++psel;
        }
    }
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
        shct[i] = 3; // Weakly neutral 3-bit reuse counters.
    psel = 512;
    brrip_counter = 0;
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

    if (way >= LLC_WAYS) // Includes any bypass notification.
        return;

    if (hit) {
        if (GetSignature(set, way) != 15U)
            SetReused(set, way, true);
        SetRRPV(set, way, 0U);
        return;
    }

    // On a fill, train from the line being evicted before replacing its state.
    const uint32_t old_signature = GetSignature(set, way);
    if (old_signature != 15U) {
        const bool reused = WasReused(set, way);
        if (reused) {
            if (shct[old_signature] < 7U)
                ++shct[old_signature];
        } else if (shct[old_signature] > 0U) {
            --shct[old_signature];
        }
        TrainSelector(set, reused);
    }

    if (type == 2U || type == 3U) {
        // Keep prefetch and writeback fills readily replaceable and untracked.
        SetRRPV(set, way, 3U);
        SetSignature(set, way, 15U);
        SetReused(set, way, false);
        return;
    }

    const uint32_t leader = set & 63U;
    const bool use_ship = (leader == 0U) ? true :
                          ((leader == 1U) ? false : (psel >= 512U));

    if (use_ship) {
        const uint32_t signature = MakeSignature(PC);
        const uint8_t confidence = shct[signature];
        SetRRPV(set, way, (confidence >= 6U) ? 0U :
                            ((confidence >= 4U) ? 1U : 3U));
        SetSignature(set, way, signature);
        SetReused(set, way, false);
    } else {
        // BRRIP: usually insert at distant RRPV, occasionally at RRPV 2.
        const uint32_t rrpv = ((brrip_counter++ & 31U) == 0U) ? 2U : 3U;
        SetRRPV(set, way, rrpv);
        if (IsDemand(type)) {
            SetSignature(set, way, MakeSignature(PC));
            SetReused(set, way, false);
        } else {
            SetSignature(set, way, 15U);
            SetReused(set, way, false);
        }
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}