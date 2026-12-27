#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// Packed metadata per set: 2 bits per way for RRPV and access class,
// plus one reused bit and one resident bit per way. Total: 24 KiB.
static uint8_t rrpv_bits[LLC_SETS][4];
static uint8_t class_bits[LLC_SETS][4];
static uint16_t reused_mask[LLC_SETS];
static uint16_t resident_mask[LLC_SETS];

// Two-bit saturating reuse-utility counters, one for each access type.
static uint8_t class_utility[4];

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3u) * 2u;
    return (uint8_t)((rrpv_bits[set][way >> 2] >> shift) & 3u);
}

static void SetRRPV(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t byte = way >> 2;
    const uint32_t shift = (way & 3u) * 2u;
    const uint8_t mask = (uint8_t)(3u << shift);
    rrpv_bits[set][byte] = (uint8_t)((rrpv_bits[set][byte] & (uint8_t)~mask) |
                                     ((value & 3u) << shift));
}

static uint8_t GetClass(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3u) * 2u;
    return (uint8_t)((class_bits[set][way >> 2] >> shift) & 3u);
}

static void SetClass(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t byte = way >> 2;
    const uint32_t shift = (way & 3u) * 2u;
    const uint8_t mask = (uint8_t)(3u << shift);
    class_bits[set][byte] = (uint8_t)((class_bits[set][byte] & (uint8_t)~mask) |
                                      ((value & 3u) << shift));
}

static void TrainClass(uint8_t access_class, bool was_reused)
{
    if (access_class > 3u)
        return;

    if (was_reused) {
        if (class_utility[access_class] < 3u)
            ++class_utility[access_class];
    } else if (class_utility[access_class] > 0u) {
        --class_utility[access_class];
    }
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 4; ++i) {
            rrpv_bits[set][i] = 0xFF; // Initially distant priority (RRPV 3).
            class_bits[set][i] = 0;
        }
        reused_mask[set] = 0;
        resident_mask[set] = 0;
    }

    // Start conservatively: classes must demonstrate reuse to earn closer insertion.
    for (uint32_t i = 0; i < 4; ++i)
        class_utility[i] = 1;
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
            const uint8_t value = GetRRPV(set, way);
            if (value < 3u)
                SetRRPV(set, way, (uint8_t)(value + 1u));
        }
    }
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;
    (void)PC;
    (void)victim_addr;

    // There is no bypass in this policy; this also safely ignores way == 16.
    if (set >= LLC_SETS || way >= LLC_WAYS)
        return;

    const uint16_t bit = (uint16_t)(1u << way);

    if (hit) {
        reused_mask[set] |= bit;
        SetRRPV(set, way, 0);
        return;
    }

    // A nonempty resident line in this slot is being replaced by the fill.
    if (resident_mask[set] & bit) {
        const uint8_t old_class = GetClass(set, way);
        const bool was_reused = (reused_mask[set] & bit) != 0;
        TrainClass(old_class, was_reused);
    }

    const uint8_t access_class = (uint8_t)(type & 3u);
    SetClass(set, way, access_class);
    reused_mask[set] &= (uint16_t)~bit;
    resident_mask[set] |= bit;

    // Utility >= 2 indicates evidence of reuse; otherwise insert at distant priority.
    const uint8_t insertion = (class_utility[access_class] >= 2u) ? 2u : 3u;
    SetRRPV(set, way, insertion);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}