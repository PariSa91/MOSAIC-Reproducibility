#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// Packed replacement metadata: 28 KiB total, plus a two-byte predictor.
// Per set: 6 bytes of 3-bit signatures, 4 bytes of 2-bit RRPVs,
// and two 16-bit masks (resident and reused).
static uint8_t signature_bits[LLC_SETS][6];
static uint8_t rrpv_bits[LLC_SETS][4];
static uint16_t resident_mask[LLC_SETS];
static uint16_t reused_mask[LLC_SETS];
static uint8_t shct[2];             // Eight 2-bit signature counters
static uint16_t selector;

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3u) * 2u;
    return (rrpv_bits[set][way >> 2] >> shift) & 3u;
}

static void SetRRPV(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t byte = way >> 2;
    const uint32_t shift = (way & 3u) * 2u;
    rrpv_bits[set][byte] = (uint8_t)((rrpv_bits[set][byte] & ~(3u << shift)) |
                                      ((value & 3u) << shift));
}

static uint8_t GetSignature(uint32_t set, uint32_t way)
{
    const uint32_t bit = way * 3u;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;
    uint16_t pair = signature_bits[set][byte];
    if (byte + 1u < 6u)
        pair |= (uint16_t)signature_bits[set][byte + 1u] << 8;
    return (uint8_t)((pair >> shift) & 7u);
}

static void SetSignature(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t bit = way * 3u;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;
    uint16_t pair = signature_bits[set][byte];
    if (byte + 1u < 6u)
        pair |= (uint16_t)signature_bits[set][byte + 1u] << 8;
    const uint16_t mask = (uint16_t)(7u << shift);
    pair = (uint16_t)((pair & ~mask) | (((uint16_t)value & 7u) << shift));
    signature_bits[set][byte] = (uint8_t)pair;
    if (byte + 1u < 6u)
        signature_bits[set][byte + 1u] = (uint8_t)(pair >> 8);
}

static uint8_t SignatureFromPC(uint64_t PC)
{
    uint64_t mixed = PC ^ (PC >> 11) ^ (PC >> 23) ^ (PC >> 37);
    mixed ^= mixed >> 5;
    return (uint8_t)(mixed & 7u);
}

static uint8_t GetSHCT(uint8_t signature)
{
    const uint32_t byte = signature >> 2;
    const uint32_t shift = (signature & 3u) * 2u;
    return (shct[byte] >> shift) & 3u;
}

static void TrainSHCT(uint8_t signature, bool reused)
{
    const uint32_t byte = signature >> 2;
    const uint32_t shift = (signature & 3u) * 2u;
    uint8_t value = (shct[byte] >> shift) & 3u;
    if (reused) {
        if (value < 3u) ++value;
    } else if (value > 0u) {
        --value;
    }
    shct[byte] = (uint8_t)((shct[byte] & ~(3u << shift)) | (value << shift));
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 6; ++i)
            signature_bits[set][i] = 0;
        for (uint32_t i = 0; i < 4; ++i)
            rrpv_bits[set][i] = 0xFF;
        resident_mask[set] = 0;
        reused_mask[set] = 0;
    }
    shct[0] = 0x55; // Weakly predict no reuse (counter value 1).
    shct[1] = 0x55;
    selector = 512;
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
            if (GetRRPV(set, way) == 3u)
                return way;
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            uint8_t value = GetRRPV(set, way);
            if (value < 3u)
                SetRRPV(set, way, value + 1u);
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

    if (set >= LLC_SETS || way >= LLC_WAYS)
        return; // Includes the required no-op for a bypass (way == 16).

    const uint16_t bit = (uint16_t)(1u << way);
    if (hit) {
        reused_mask[set] |= bit;
        SetRRPV(set, way, 0);
        return;
    }

    // Train on eviction, not on initial fills into empty ways.
    if (resident_mask[set] & bit) {
        const uint8_t old_signature = GetSignature(set, way);
        const bool was_reused = (reused_mask[set] & bit) != 0;
        TrainSHCT(old_signature, was_reused);

        // Set 0 is the SRRIP leader; set 1 is the SHiP leader.
        if ((set & 63u) == 0u) {
            if (selector > 0u) --selector;
        } else if ((set & 63u) == 1u) {
            if (selector < 1023u) ++selector;
        }
    }

    const uint32_t leader = set & 63u;
    const bool use_srrip = (leader == 0u) ||
                           (leader != 1u && selector >= 512u);

    uint8_t insertion = 3;
    if (type == 0u || type == 1u) { // LOAD or RFO
        if (use_srrip)
            insertion = 2;
        else if (GetSHCT(SignatureFromPC(PC)) >= 2u)
            insertion = 2;
    }
    // PREFETCH and WRITEBACK fills are inserted with distant priority.

    SetSignature(set, way, SignatureFromPC(PC));
    SetRRPV(set, way, insertion);
    resident_mask[set] |= bit;
    reused_mask[set] &= (uint16_t)~bit;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}