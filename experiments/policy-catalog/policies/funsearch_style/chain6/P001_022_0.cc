#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// Per-line metadata: 2-bit RRPV, 4-bit signature, and 1 reuse bit.
// This occupies 28 KiB; the signature predictor and selectors fit within
// the remaining metadata budget.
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
    const uint64_t mixed = (pc >> 2) ^ (pc >> 10) ^ (pc >> 17) ^ (pc >> 29);
    return static_cast<uint32_t>(mixed % 15U); // 15 is the untracked sentinel.
}

static bool IsDemand(uint32_t type)
{
    return type == 0U || type == 1U; // LOAD or RFO
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 4; ++i)
            packed_rrpv[set][i] = 0xFF; // Initial RRPV 3.
        for (uint32_t i = 0; i < 8; ++i)
            packed_sig[set][i] = 0xFF; // Initial signature sentinel 15.
        reused_bits[set][0] = 0;
        reused_bits[set][1] = 0;
    }

    for (uint32_t i = 0; i < 15; ++i)
        shct[i] = 2; // 3-bit reuse counters, initially biased toward low confidence.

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

    if (way >= LLC_WAYS)
        return;

    if (hit) {
        if (GetSignature(set, way) != 15U)
            SetReused(set, way, true);
        SetRRPV(set, way, 0U);
        return;
    }

    // Train the shared signature predictor from the line evicted at this way.
    const uint32_t old_signature = GetSignature(set, way);
    if (old_signature != 15U) {
        if (WasReused(set, way)) {
            if (shct[old_signature] < 7U)
                ++shct[old_signature];
        } else if (shct[old_signature] > 0U) {
            --shct[old_signature];
        }
    }

    const uint32_t leader = set & 63U;
    if (IsDemand(type)) {
        // A miss penalizes its leader policy: lower PSEL favors SHiP,
        // while higher PSEL favors BRRIP less and therefore selects SHiP.
        if (leader == 0U && psel > 0U)
            --psel; // SHiP leader miss
        else if (leader == 1U && psel < 1023U)
            ++psel; // BRRIP leader miss
    }

    bool use_ship;
    if (leader == 0U)
        use_ship = true;
    else if (leader == 1U)
        use_ship = false;
    else
        use_ship = (psel < 512U);

    if (!IsDemand(type)) {
        // Keep prefetch and writeback fills easy to evict and out of SHiP training.
        SetRRPV(set, way, 3U);
        SetSignature(set, way, 15U);
        SetReused(set, way, false);
        return;
    }

    const uint32_t signature = MakeSignature(PC);
    if (use_ship) {
        const uint8_t confidence = shct[signature];
        SetRRPV(set, way, (confidence >= 5U) ? 0U :
                            ((confidence >= 3U) ? 2U : 3U));
    } else {
        // BRRIP: insert at RRPV 3, with a rare RRPV-2 insertion.
        ++brrip_counter;
        SetRRPV(set, way, ((brrip_counter & 31U) == 0U) ? 2U : 3U);
    }

    SetSignature(set, way, signature);
    SetReused(set, way, false);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}