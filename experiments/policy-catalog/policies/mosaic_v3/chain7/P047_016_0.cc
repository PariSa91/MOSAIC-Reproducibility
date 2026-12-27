#include "../inc/champsim_crc2.h"
#include <cstdint>
#include <cstring>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define LINE_COUNT (LLC_SETS * LLC_WAYS)
#define LINE_SKETCH_BYTES ((LINE_COUNT * 6) / 8)

// Six transition bits per line: 24 KiB. Per-set state uses 4 bytes: 8 KiB.
static uint8_t line_sketch[LINE_SKETCH_BYTES];
static uint32_t set_state[LLC_SETS];

// State layout: recurrent buckets [0:5], seen buckets [6:11],
// previous type [12:13], previous-type-valid [14], window count [15:19],
// rotating tie start [20:23].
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
    return (previous_type * 5 + type * 3 + (previous_type ^ type)) % 6;
}

void InitReplacementState()
{
    std::memset(line_sketch, 0, sizeof(line_sketch));
    std::memset(set_state, 0, sizeof(set_state));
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
    const uint32_t recurrent = state & 0x3F;
    const uint32_t tie_start = (state >> 20) & 0x0F;
    uint32_t coverage_count[6] = {0, 0, 0, 0, 0, 0};

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint8_t sketch = GetLineSketch(set * LLC_WAYS + way);
        for (uint32_t bucket = 0; bucket < 6; ++bucket)
            if ((recurrent & (1u << bucket)) && (sketch & (1u << bucket)))
                ++coverage_count[bucket];
    }

    // Preserve the parent’s primary objective: minimize lost sole coverage.
    // Rotate only among equal-loss choices, including lines with no evidence.
    uint32_t victim = tie_start;
    uint32_t lowest_loss = 7;
    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (tie_start + offset) & 0x0F;
        const uint8_t sketch = GetLineSketch(set * LLC_WAYS + way);
        uint32_t loss = 0;
        for (uint32_t bucket = 0; bucket < 6; ++bucket)
            if ((recurrent & (1u << bucket)) &&
                (sketch & (1u << bucket)) && coverage_count[bucket] == 1)
                ++loss;

        if (loss < lowest_loss) {
            lowest_loss = loss;
            victim = way;
        }
    }

    set_state[set] = (state & ~(0x0Fu << 20)) | (((victim + 1) & 0x0F) << 20);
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
    uint32_t recurrent = state & 0x3F;
    uint32_t seen = (state >> 6) & 0x3F;
    uint32_t previous_type = (state >> 12) & 0x03;
    uint32_t previous_valid = (state >> 14) & 0x01;
    uint32_t window_count = (state >> 15) & 0x1F;
    const uint32_t tie_start = (state >> 20) & 0x0F;

    // Start a fresh temporal episode before processing its first access.
    // Expire the line sketches as well as recurrence evidence so stale support
    // cannot continue to influence victim choice in later windows.
    if (window_count == 31) {
        recurrent = 0;
        seen = 0;
        for (uint32_t w = 0; w < LLC_WAYS; ++w)
            SetLineSketch(set * LLC_WAYS + w, 0);
        window_count = 0;
    } else {
        ++window_count;
    }

    if (hit && previous_valid) {
        const uint32_t bucket = TransitionBucket(previous_type, type);
        const uint32_t bit = 1u << bucket;
        if (seen & bit)
            recurrent |= bit;
        seen |= bit;
        const uint32_t index = set * LLC_WAYS + way;
        SetLineSketch(index, static_cast<uint8_t>(GetLineSketch(index) | bit));
    } else if (!hit) {
        // A new fill starts without demonstrated transition evidence.
        SetLineSketch(set * LLC_WAYS + way, 0);
    }

    previous_type = type;
    previous_valid = 1;
    set_state[set] = recurrent |
                     (seen << 6) |
                     (previous_type << 12) |
                     (previous_valid << 14) |
                     (window_count << 15) |
                     (tie_start << 20);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}