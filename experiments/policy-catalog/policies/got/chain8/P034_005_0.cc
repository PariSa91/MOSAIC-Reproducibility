#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// Packed per-line metadata: 4-bit signature, 1-bit reuse outcome, 2-bit RRPV.
static uint8_t signature_bits[LLC_SETS][8];
static uint8_t reused_bits[LLC_SETS][2];
static uint8_t rrpv_bits[LLC_SETS][4];
// 2-bit predictor counters for 16 PC signatures.
static uint8_t signature_predictor[8];
// Per-set pending victim: 0..15 valid victim, 16 empty way, 17 bypass, 18 none.
static uint8_t pending_victim[LLC_SETS];

static uint8_t SignatureFromPC(uint64_t pc)
{
    uint64_t x = pc;
    x ^= x >> 17;
    x *= 0x9E3779B185EBCA87ULL;
    x ^= x >> 29;
    x *= 0xC2B2AE3D27D4EB4FULL;
    x ^= x >> 32;
    return (uint8_t)(x & 15u);
}

static uint8_t GetSignature(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 1u) * 4u;
    return (uint8_t)((signature_bits[set][way >> 1] >> shift) & 15u);
}

static void SetSignature(uint32_t set, uint32_t way, uint8_t signature)
{
    const uint32_t shift = (way & 1u) * 4u;
    uint8_t &byte = signature_bits[set][way >> 1];
    byte = (uint8_t)((byte & (uint8_t)~(15u << shift)) |
                     ((signature & 15u) << shift));
}

static uint8_t GetReused(uint32_t set, uint32_t way)
{
    return (uint8_t)((reused_bits[set][way >> 3] >> (way & 7u)) & 1u);
}

static void SetReused(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t shift = way & 7u;
    uint8_t &byte = reused_bits[set][way >> 3];
    byte = (uint8_t)((byte & (uint8_t)~(1u << shift)) |
                     ((value & 1u) << shift));
}

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3u) * 2u;
    return (uint8_t)((rrpv_bits[set][way >> 2] >> shift) & 3u);
}

static void SetRRPV(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t shift = (way & 3u) * 2u;
    uint8_t &byte = rrpv_bits[set][way >> 2];
    byte = (uint8_t)((byte & (uint8_t)~(3u << shift)) |
                     ((value & 3u) << shift));
}

static uint8_t GetPrediction(uint8_t signature)
{
    const uint32_t shift = (signature & 3u) * 2u;
    return (uint8_t)((signature_predictor[signature >> 2] >> shift) & 3u);
}

static void TrainPrediction(uint8_t signature, uint8_t reused)
{
    const uint32_t shift = (signature & 3u) * 2u;
    uint8_t &byte = signature_predictor[signature >> 2];
    uint8_t counter = (uint8_t)((byte >> shift) & 3u);
    if (reused) {
        if (counter < 3u)
            ++counter;
    } else if (counter > 0u) {
        --counter;
    }
    byte = (uint8_t)((byte & (uint8_t)~(3u << shift)) |
                     (counter << shift));
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 8u; ++i)
            signature_bits[set][i] = 0;
        for (uint32_t i = 0; i < 2u; ++i)
            reused_bits[set][i] = 0;
        for (uint32_t i = 0; i < 4u; ++i)
            rrpv_bits[set][i] = 0xFFu; // Start at RRPV 3.
        pending_victim[set] = 18u;
    }
    for (uint32_t i = 0; i < 8u; ++i)
        signature_predictor[i] = 0x55u; // Weakly neutral (counter value 1).
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)paddr;
    if (set >= LLC_SETS)
        return 0;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid) {
            pending_victim[set] = 16u;
            return way;
        }
    }

    uint32_t victim = 0;
    uint8_t max_rrpv = 0;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint8_t value = GetRRPV(set, way);
        if (value > max_rrpv) {
            max_rrpv = value;
            victim = way;
        }
    }

    // Be conservative: bypass only a cold-signature request facing a recently
    // reused candidate, and never bypass a writeback.
    const uint8_t incoming_signature = SignatureFromPC(PC);
    if (type != 3u && GetPrediction(incoming_signature) == 0u &&
        max_rrpv <= 1u && GetReused(set, victim)) {
        pending_victim[set] = 17u;
        return 16u;
    }

    // SRRIP aging: advance all lines until an eviction candidate reaches 3.
    while (max_rrpv < 3u) {
        max_rrpv = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            uint8_t value = GetRRPV(set, way);
            if (value < 3u)
                ++value;
            SetRRPV(set, way, value);
            if (value > max_rrpv)
                max_rrpv = value;
        }
    }
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (GetRRPV(set, way) == 3u) {
            victim = way;
            break;
        }
    }
    pending_victim[set] = (uint8_t)victim;
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;
    (void)victim_addr;
    if (set >= LLC_SETS)
        return;

    if (way >= LLC_WAYS) {
        pending_victim[set] = 18u;
        return;
    }

    if (hit) {
        SetReused(set, way, 1u);
        SetRRPV(set, way, 0u);
        return;
    }

    if (pending_victim[set] == way) {
        TrainPrediction(GetSignature(set, way), GetReused(set, way));
    }
    pending_victim[set] = 18u;

    const uint8_t signature = SignatureFromPC(PC);
    SetSignature(set, way, signature);
    SetReused(set, way, 0u);

    if (type == 3u) {
        // Preserve writebacks, but do not grant them the highest protection.
        SetRRPV(set, way, 2u);
    } else if (type == 2u) {
        // Prefetches enter at low priority; a later hit promotes the line.
        SetRRPV(set, way, 3u);
    } else {
        // Reuse-predicting signatures receive a near-MRU insertion position.
        SetRRPV(set, way, GetPrediction(signature) >= 2u ? 0u : 3u);
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}