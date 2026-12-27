#include "../inc/champsim_crc2.h"
#include <cstdint>
#include <cstring>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define LINE_COUNT (LLC_SETS * LLC_WAYS)
#define TRANSITION_BUCKETS 4

// Four transition bits per line: 16 KiB. One 64-bit state word per set: 16 KiB.
static uint8_t line_sketch[LINE_COUNT / 2];
static uint64_t set_state[LLC_SETS];

static uint32_t GetField(uint64_t state, uint32_t shift, uint64_t mask)
{
    return static_cast<uint32_t>((state >> shift) & mask);
}

static uint8_t GetLineSketch(uint32_t index)
{
    const uint8_t packed = line_sketch[index >> 1];
    return static_cast<uint8_t>((index & 1) ? (packed >> 4) : (packed & 0x0F));
}

static void SetLineSketch(uint32_t index, uint8_t sketch)
{
    const uint32_t byte_index = index >> 1;
    const uint8_t packed = line_sketch[byte_index];
    sketch &= 0x0F;
    if (index & 1)
        line_sketch[byte_index] = static_cast<uint8_t>((packed & 0x0F) | (sketch << 4));
    else
        line_sketch[byte_index] = static_cast<uint8_t>((packed & 0xF0) | sketch);
}

static uint64_t PackSetState(const uint8_t demand_debt[TRANSITION_BUCKETS],
                             const uint8_t writeback_debt[TRANSITION_BUCKETS],
                             uint32_t active, uint32_t previous_type,
                             uint32_t last_bucket, uint32_t access_count,
                             uint32_t tie_start, uint32_t decay_cursor)
{
    uint64_t state = 0;
    for (uint32_t b = 0; b < TRANSITION_BUCKETS; ++b) {
        state |= static_cast<uint64_t>(demand_debt[b] & 0x07) << (b * 3);
        state |= static_cast<uint64_t>(writeback_debt[b] & 0x07) << (12 + b * 3);
    }
    state |= static_cast<uint64_t>(active & 0x0F) << 24;
    state |= static_cast<uint64_t>(previous_type & 0x03) << 28;
    state |= static_cast<uint64_t>(last_bucket & 0x07) << 30;
    state |= static_cast<uint64_t>(access_count & 0x3F) << 33;
    state |= static_cast<uint64_t>(tie_start & 0x0F) << 39;
    state |= static_cast<uint64_t>(decay_cursor & 0x03) << 43;
    return state;
}

static uint32_t TransitionBucket(uint32_t previous_type, uint32_t type)
{
    return (previous_type + 3 * type) & 0x03;
}

void InitReplacementState()
{
    std::memset(line_sketch, 0, sizeof(line_sketch));
    std::memset(set_state, 0, sizeof(set_state));

    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        uint8_t demand_debt[TRANSITION_BUCKETS] = {0, 0, 0, 0};
        uint8_t writeback_debt[TRANSITION_BUCKETS] = {0, 0, 0, 0};
        // last_bucket == 7 means no qualifying hit transition has been seen.
        set_state[set] = PackSetState(demand_debt, writeback_debt, 0, 0, 7, 0, 0, 0);
    }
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

    const uint64_t state = set_state[set];
    const uint32_t active = GetField(state, 24, 0x0F);
    const uint32_t tie_start = GetField(state, 39, 0x0F);
    uint8_t demand_debt[TRANSITION_BUCKETS];
    uint8_t writeback_debt[TRANSITION_BUCKETS];

    for (uint32_t b = 0; b < TRANSITION_BUCKETS; ++b) {
        demand_debt[b] = static_cast<uint8_t>(GetField(state, b * 3, 0x07));
        writeback_debt[b] = static_cast<uint8_t>(GetField(state, 12 + b * 3, 0x07));
    }

    uint32_t victim = tie_start;
    uint32_t lowest_score = 0xFFFFFFFFu;
    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (tie_start + offset) & 0x0F;
        const uint32_t index = set * LLC_WAYS + way;
        const uint32_t sketch = GetLineSketch(index) & active;
        uint32_t score = 0;

        for (uint32_t b = 0; b < TRANSITION_BUCKETS; ++b) {
            if (sketch & (1u << b)) {
                // Keep both feedback channels in the transition score. The extra
                // writeback weight targets the parent's writeback-hit deficit.
                score += static_cast<uint32_t>(demand_debt[b]) +
                         2u * static_cast<uint32_t>(writeback_debt[b]);
            }
        }

        if (score < lowest_score) {
            lowest_score = score;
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

    if (type > 3)
        type = 0;

    const uint64_t state = set_state[set];
    uint8_t demand_debt[TRANSITION_BUCKETS];
    uint8_t writeback_debt[TRANSITION_BUCKETS];
    for (uint32_t b = 0; b < TRANSITION_BUCKETS; ++b) {
        demand_debt[b] = static_cast<uint8_t>(GetField(state, b * 3, 0x07));
        writeback_debt[b] = static_cast<uint8_t>(GetField(state, 12 + b * 3, 0x07));
    }

    uint32_t active = GetField(state, 24, 0x0F);
    const uint32_t previous_type = GetField(state, 28, 0x03);
    uint32_t last_bucket = GetField(state, 30, 0x07);
    uint32_t access_count = GetField(state, 33, 0x3F);
    uint32_t tie_start = GetField(state, 39, 0x0F);
    uint32_t decay_cursor = GetField(state, 43, 0x03);
    const uint32_t bucket = TransitionBucket(previous_type, type);
    const uint32_t bit = 1u << bucket;

    if (hit) {
        if (way < LLC_WAYS) {
            const uint32_t index = set * LLC_WAYS + way;
            SetLineSketch(index, static_cast<uint8_t>(GetLineSketch(index) | bit));
        }

        uint8_t *debt = (type == 3) ? writeback_debt : demand_debt;
        if (debt[bucket] > 0)
            --debt[bucket];

        // Qualify a bucket only when the same transition recurs on successful hits.
        if (last_bucket == bucket)
            active |= bit;
        last_bucket = bucket;
    } else {
        uint8_t *debt = (type == 3) ? writeback_debt : demand_debt;
        if (debt[bucket] < 7)
            ++debt[bucket];

        if (way < LLC_WAYS) {
            SetLineSketch(set * LLC_WAYS + way, 0);
            tie_start = (way + 1) & 0x0F;
        } else {
            tie_start = (tie_start + 1) & 0x0F;
        }
        // Misses do not interrupt the successful-hit recurrence sequence.
    }

    access_count = (access_count + 1) & 0x3F;
    if (access_count == 0) {
        const uint32_t clear_bit = 1u << decay_cursor;
        active &= ~clear_bit;
        if (demand_debt[decay_cursor] > 0)
            --demand_debt[decay_cursor];
        if (writeback_debt[decay_cursor] > 0)
            --writeback_debt[decay_cursor];

        for (uint32_t w = 0; w < LLC_WAYS; ++w) {
            const uint32_t index = set * LLC_WAYS + w;
            SetLineSketch(index, static_cast<uint8_t>(GetLineSketch(index) & ~clear_bit));
        }
        decay_cursor = (decay_cursor + 1) & 0x03;
    }

    set_state[set] = PackSetState(demand_debt, writeback_debt, active,
                                  type, last_bucket, access_count,
                                  tie_start, decay_cursor);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}