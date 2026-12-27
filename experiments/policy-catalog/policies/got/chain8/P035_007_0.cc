#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// Per line: 5-bit PC signature plus one reuse bit (24 KiB total).
static uint8_t line_metadata[LLC_SETS][12];
// Packed 15-bit Tree-PLRU state per set (3840 bytes).
static uint8_t tree_bits[3840];
// One validity bit per way (4096 bytes).
static uint16_t metadata_valid[LLC_SETS];
// Thirty-two 2-bit reuse predictors (8 bytes).
static uint8_t reuse_predictors[8];

static uint8_t SignatureFromPC(uint64_t PC)
{
    uint64_t x = PC >> 2;
    x ^= x >> 17;
    x *= 0x9E3779B185EBCA87ULL;
    x ^= x >> 29;
    x *= 0xC2B2AE3D27D4EB4FULL;
    x ^= x >> 32;
    return (uint8_t)(x & 31u);
}

static uint8_t GetLineMetadata(uint32_t set, uint32_t way)
{
    const uint32_t bit = way * 6u;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;
    uint16_t pair = line_metadata[set][byte];
    if (byte + 1u < 12u)
        pair |= (uint16_t)line_metadata[set][byte + 1u] << 8;
    return (uint8_t)((pair >> shift) & 63u);
}

static void SetLineMetadata(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t bit = way * 6u;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;
    uint16_t pair = line_metadata[set][byte];
    if (byte + 1u < 12u)
        pair |= (uint16_t)line_metadata[set][byte + 1u] << 8;
    const uint16_t mask = (uint16_t)(63u << shift);
    pair = (uint16_t)((pair & (uint16_t)~mask) |
                      (((uint16_t)value & 63u) << shift));
    line_metadata[set][byte] = (uint8_t)pair;
    if (byte + 1u < 12u)
        line_metadata[set][byte + 1u] = (uint8_t)(pair >> 8);
}

static uint8_t GetPredictor(uint8_t signature)
{
    const uint32_t bit = (uint32_t)signature * 2u;
    return (uint8_t)((reuse_predictors[bit >> 3] >> (bit & 7u)) & 3u);
}

static void SetPredictor(uint8_t signature, uint8_t value)
{
    const uint32_t bit = (uint32_t)signature * 2u;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;
    reuse_predictors[byte] = (uint8_t)((reuse_predictors[byte] &
                              (uint8_t)~(3u << shift)) |
                              ((value & 3u) << shift));
}

static void TrainPredictor(uint8_t signature, bool reused)
{
    uint8_t value = GetPredictor(signature);
    if (reused) {
        if (value < 3u)
            ++value;
    } else if (value > 0u) {
        --value;
    }
    SetPredictor(signature, value);
}

static bool GetTreeBit(uint32_t set, uint32_t node)
{
    const uint32_t bit = set * 15u + node;
    return ((tree_bits[bit >> 3] >> (bit & 7u)) & 1u) != 0;
}

static void SetTreeBit(uint32_t set, uint32_t node, bool value)
{
    const uint32_t bit = set * 15u + node;
    const uint8_t mask = (uint8_t)(1u << (bit & 7u));
    if (value)
        tree_bits[bit >> 3] |= mask;
    else
        tree_bits[bit >> 3] &= (uint8_t)~mask;
}

static void TouchTree(uint32_t set, uint32_t way)
{
    uint32_t node = 0;
    for (uint32_t depth = 0; depth < 4u; ++depth) {
        const uint32_t branch = (way >> (3u - depth)) & 1u;
        // Point the node toward the subtree not just accessed.
        SetTreeBit(set, node, branch == 0u);
        node = node * 2u + 1u + branch;
    }
}

static uint32_t TreeVictim(uint32_t set)
{
    uint32_t node = 0;
    uint32_t way = 0;
    for (uint32_t depth = 0; depth < 4u; ++depth) {
        const uint32_t branch = GetTreeBit(set, node) ? 1u : 0u;
        way = (way << 1) | branch;
        node = node * 2u + 1u + branch;
    }
    return way;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        metadata_valid[set] = 0;
        for (uint32_t byte = 0; byte < 12u; ++byte)
            line_metadata[set][byte] = 0;
    }
    for (uint32_t byte = 0; byte < 3840u; ++byte)
        tree_bits[byte] = 0;
    for (uint32_t byte = 0; byte < 8u; ++byte)
        reuse_predictors[byte] = 0x55u; // weakly trained initial state
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)paddr;
    if (set >= LLC_SETS)
        return 0;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const uint32_t victim = TreeVictim(set);
    if (type != 3u) { // Never bypass a writeback.
        const uint8_t incoming_signature = SignatureFromPC(PC);
        const uint8_t victim_metadata = GetLineMetadata(set, victim);
        const uint8_t victim_signature = (uint8_t)(victim_metadata & 31u);
        const uint8_t incoming_score = GetPredictor(incoming_signature);
        const uint8_t victim_score = GetPredictor(victim_signature);

        // Be conservative for demand/RFO; prefetches must be at least as
        // promising as the candidate they would displace.
        if (type == 2u) {
            if (incoming_score < victim_score)
                return 16u;
        } else if ((uint32_t)incoming_score + 1u < (uint32_t)victim_score) {
            return 16u;
        }
    }
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;
    (void)victim_addr;
    (void)type;
    if (set >= LLC_SETS || way >= LLC_WAYS)
        return; // Includes bypass updates (way == 16).

    const uint16_t way_mask = (uint16_t)(1u << way);
    if (hit) {
        if (metadata_valid[set] & way_mask) {
            const uint8_t old = GetLineMetadata(set, way);
            SetLineMetadata(set, way, (uint8_t)(old | 32u));
        } else {
            SetLineMetadata(set, way,
                            (uint8_t)(SignatureFromPC(PC) | 32u));
            metadata_valid[set] |= way_mask;
        }
    } else {
        if (metadata_valid[set] & way_mask) {
            const uint8_t old = GetLineMetadata(set, way);
            TrainPredictor((uint8_t)(old & 31u), (old & 32u) != 0);
        }
        SetLineMetadata(set, way, SignatureFromPC(PC));
        metadata_valid[set] |= way_mask;
    }
    TouchTree(set, way);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}