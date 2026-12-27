#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define LLC_LINES (LLC_SETS * LLC_WAYS)

// Seven bits per line: 2-bit RRPV, 4-bit signature, and 1 reuse bit.
// The packed line state occupies 28 KiB. The predictor uses 4 additional bytes.
static uint8_t line_meta[(LLC_LINES * 7) / 8];
static uint8_t ship_predictor[4]; // sixteen 2-bit counters
static uint16_t policy_selector;

static uint8_t GetMeta(uint32_t set, uint32_t way)
{
    const uint32_t index = set * LLC_WAYS + way;
    const uint32_t bitpos = index * 7;
    const uint32_t bytepos = bitpos >> 3;
    const uint32_t shift = bitpos & 7u;

    uint16_t value = (uint16_t)(line_meta[bytepos] >> shift);
    if (shift > 1)
        value |= (uint16_t)line_meta[bytepos + 1] << (8 - shift);
    return (uint8_t)(value & 0x7fu);
}

static void SetMeta(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t index = set * LLC_WAYS + way;
    const uint32_t bitpos = index * 7;
    const uint32_t bytepos = bitpos >> 3;
    const uint32_t shift = bitpos & 7u;
    value &= 0x7fu;

    if (shift <= 1) {
        const uint8_t mask = (uint8_t)(0x7fu << shift);
        line_meta[bytepos] = (uint8_t)((line_meta[bytepos] & (uint8_t)~mask) |
                                       (uint8_t)(value << shift));
    } else {
        const uint32_t low_bits = 8 - shift;
        const uint8_t low_mask = (uint8_t)((1u << low_bits) - 1u);
        line_meta[bytepos] = (uint8_t)((line_meta[bytepos] & (uint8_t)~(low_mask << shift)) |
                                       (uint8_t)((value & low_mask) << shift));
        const uint8_t high_mask = (uint8_t)((1u << (7 - low_bits)) - 1u);
        line_meta[bytepos + 1] = (uint8_t)((line_meta[bytepos + 1] & (uint8_t)~high_mask) |
                                           (uint8_t)((value >> low_bits) & high_mask));
    }
}

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    return (uint8_t)(GetMeta(set, way) & 3u);
}

static void SetRRPV(uint32_t set, uint32_t way, uint8_t rrpv)
{
    uint8_t meta = GetMeta(set, way);
    meta = (uint8_t)((meta & 0x7cu) | (rrpv & 3u));
    SetMeta(set, way, meta);
}

static uint8_t GetSignature(uint32_t set, uint32_t way)
{
    return (uint8_t)((GetMeta(set, way) >> 2) & 0x0fu);
}

static uint8_t GetReused(uint32_t set, uint32_t way)
{
    return (uint8_t)((GetMeta(set, way) >> 6) & 1u);
}

static uint8_t GetPredictor(uint8_t signature)
{
    const uint32_t bitpos = (signature & 15u) * 2u;
    return (uint8_t)((ship_predictor[bitpos >> 3] >> (bitpos & 7u)) & 3u);
}

static void SetPredictor(uint8_t signature, uint8_t value)
{
    const uint32_t bitpos = (signature & 15u) * 2u;
    const uint32_t bytepos = bitpos >> 3;
    const uint32_t shift = bitpos & 7u;
    const uint8_t mask = (uint8_t)(3u << shift);
    ship_predictor[bytepos] = (uint8_t)((ship_predictor[bytepos] & (uint8_t)~mask) |
                                        ((value & 3u) << shift));
}

static uint8_t MakeSignature(uint64_t PC)
{
    uint64_t folded = PC ^ (PC >> 11) ^ (PC >> 23) ^ (PC >> 37);
    folded ^= folded >> 7;
    return (uint8_t)(folded % 15u); // signature 15 marks an ineligible low-priority fill
}

static bool UseSignaturePolicy(uint32_t set)
{
    const uint32_t leader = set & 63u;
    if (leader == 0)
        return false; // SRRIP leader
    if (leader == 1)
        return true;  // signature-guided leader
    return policy_selector >= 512;
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < (LLC_LINES * 7) / 8; ++i)
        line_meta[i] = 0;
    for (uint32_t i = 0; i < 4; ++i)
        ship_predictor[i] = 0x55u; // all counters start weakly not-reused (01)

    // Invalid lines are initialized to distant re-reference priority.
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            SetMeta(set, way, 3u);
    }
    policy_selector = 512;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    const uint32_t leader = set & 63u;
    if (leader == 0 && policy_selector > 0)
        --policy_selector;
    else if (leader == 1 && policy_selector < 1023)
        ++policy_selector;

    // RRIP victim selection is shared by both dueling policies.
    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (GetRRPV(set, way) == 3) {
                // Train on eviction using whether this line was ever re-referenced.
                const uint8_t signature = GetSignature(set, way);
                if (signature < 15) {
                    uint8_t counter = GetPredictor(signature);
                    if (GetReused(set, way)) {
                        if (counter < 3)
                            ++counter;
                    } else if (counter > 0) {
                        --counter;
                    }
                    SetPredictor(signature, counter);
                }
                return way;
            }
        }
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint8_t rrpv = GetRRPV(set, way);
            if (rrpv < 3)
                SetRRPV(set, way, (uint8_t)(rrpv + 1));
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
        return; // includes bypass updates

    if (hit) {
        uint8_t meta = GetMeta(set, way);
        meta = (uint8_t)((meta & 0x7cu) | 0x40u); // mark re-reference
        SetMeta(set, way, meta);
        SetRRPV(set, way, 0);
        return;
    }

    const bool low_priority = (type == 2 || type == 3);
    uint8_t signature = low_priority ? 15u : MakeSignature(PC);
    uint8_t rrpv;

    if (low_priority) {
        rrpv = 3;
    } else if (!UseSignaturePolicy(set)) {
        rrpv = 2;
    } else {
        // Predicted reuse gets near-MRU insertion; otherwise insert as distant.
        rrpv = (GetPredictor(signature) >= 2) ? 1u : 3u;
    }

    SetMeta(set, way, (uint8_t)(rrpv | (signature << 2)));
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}