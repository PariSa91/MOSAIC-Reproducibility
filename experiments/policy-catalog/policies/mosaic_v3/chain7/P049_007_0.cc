#include "../inc/champsim_crc2.h"
#include <cstdint>
#include <cstring>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define LINE_COUNT (LLC_SETS * LLC_WAYS)
#define LINE_SKETCH_BYTES ((LINE_COUNT * 6) / 8)

// Six bits per line: 24 KiB total. Four bytes per set: 8 KiB total.
// Combined replacement metadata is exactly 32 KiB.
static uint8_t line_sketch[LINE_SKETCH_BYTES];
static uint32_t set_state[LLC_SETS];

static uint8_t GetLineSketch(uint32_t index)
{
    const uint32_t bitpos = index * 6;
    const uint32_t bytepos = bitpos >> 3;
    const uint32_t shift = bitpos & 7;
    uint16_t value = line_sketch[bytepos];
    if (bytepos + 1 < LINE_SKETCH_BYTES)
        value |= static_cast<uint16_t>(line_sketch[bytepos + 1]) << 8;
    return static_cast<uint8_t>((value >> shift) & 0x3F);
}

static void SetLineSketch(uint32_t index, uint8_t sketch)
{
    const uint32_t bitpos = index * 6;
    const uint32_t bytepos = bitpos >> 3;
    const uint32_t shift = bitpos & 7;
    uint16_t value = line_sketch[bytepos];
    if (bytepos + 1 < LINE_SKETCH_BYTES)
        value |= static_cast<uint16_t>(line_sketch[bytepos + 1]) << 8;

    const uint16_t mask = static_cast<uint16_t>(0x3F) << shift;
    value = static_cast<uint16_t>((value & ~mask) |
                                  ((static_cast<uint16_t>(sketch) << shift) & mask));
    line_sketch[bytepos] = static_cast<uint8_t>(value & 0xFF);
    if (bytepos + 1 < LINE_SKETCH_BYTES)
        line_sketch[bytepos + 1] = static_cast<uint8_t>(value >> 8);
}

static uint32_t TransitionBucket(uint32_t previous_type, uint32_t type)
{
    // Fold the 16 directed type transitions into six buckets.
    return (previous_type * 5 + type * 3 + (previous_type ^ type)) % 6;
}

void InitReplacementState()
{
    std::memset(line_sketch, 0, sizeof(line_sketch));
    std::memset(set_state, 0, sizeof(set_state));
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        set_state[set] = (7u << 8); // No previous successful-hit transition.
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

    const uint32_t state = set_state[set];
    const uint32_t active = state & 0x3F;
    const uint32_t tie_start = (state >> 14) & 0x0F;

    uint32_t victim = tie_start;
    uint32_t lowest_coverage = 7;
    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (tie_start + offset) & 0x0F;
        const uint32_t index = set * LLC_WAYS + way;
        const uint32_t coverage = __builtin_popcount(
            static_cast<unsigned int>(GetLineSketch(index) & active));
        if (coverage < lowest_coverage) {
            lowest_coverage = coverage;
            victim = way;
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
    (void)PC;
    (void)victim_addr;

    if (way >= LLC_WAYS)
        return;
    if (type > 3)
        type = 0;

    uint32_t state = set_state[set];
    uint32_t active = state & 0x3F;
    uint32_t previous_type = (state >> 6) & 0x03;
    uint32_t last_bucket = (state >> 8) & 0x07;
    uint32_t access_count = (state >> 11) & 0x0F;
    uint32_t tie_start = (state >> 14) & 0x0F;

    const uint32_t index = set * LLC_WAYS + way;
    if (hit) {
        const uint32_t bucket = TransitionBucket(previous_type, type);
        SetLineSketch(index, static_cast<uint8_t>(GetLineSketch(index) | (1u << bucket)));

        // A transition becomes active only after a consecutive recurrence
        // among successful-hit transition observations.
        if (last_bucket == bucket)
            active |= (1u << bucket);
        last_bucket = bucket;
    } else {
        // A newly installed line has no demonstrated transition coverage.
        SetLineSketch(index, 0);
        // Advance the set's rotating tie pointer after a fill/replacement.
        tie_start = (way + 1) & 0x0F;
    }

    previous_type = type;
    access_count = (access_count + 1) & 0x0F;
    if (access_count == 0) {
        const uint32_t decay_bucket = (state >> 18) % 6;
        active &= ~(1u << decay_bucket);
        for (uint32_t w = 0; w < LLC_WAYS; ++w) {
            const uint32_t line_index = set * LLC_WAYS + w;
            SetLineSketch(line_index,
                          static_cast<uint8_t>(GetLineSketch(line_index) & ~(1u << decay_bucket)));
        }
        state = (state & ~(0x7u << 18)) | (((decay_bucket + 1) % 6) << 18);
    }

    state = (state & ~((0x3Fu) | (0x03u << 6) | (0x07u << 8) |
                       (0x0Fu << 11) | (0x0Fu << 14))) |
            active | (previous_type << 6) | (last_bucket << 8) |
            (access_count << 11) | (tie_start << 14);
    set_state[set] = state;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}