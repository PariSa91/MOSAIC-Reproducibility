#include "../inc/champsim_crc2.h"

#include <stdint.h>

#define LLC_SETS 2048
#define LLC_WAYS 16

struct SetState {
    uint16_t plru;
    uint16_t source;
    uint16_t destination;
    uint16_t last_writeback_fp;
    uint32_t wb_age; // Four packed 2-bit writeback-recency ages per byte.
    uint8_t confidence;
    uint8_t demand_count;
    uint8_t have_last_writeback;
};

static SetState state[LLC_SETS];
static_assert(sizeof(SetState) <= 16, "Replacement metadata exceeds 32 KiB");

static uint16_t fingerprint(uint64_t tag)
{
    tag ^= tag >> 33;
    tag *= 0xff51afd7ed558ccdULL;
    tag ^= tag >> 33;
    tag *= 0xc4ceb9fe1a85ec53ULL;
    tag ^= tag >> 33;
    return static_cast<uint16_t>(tag);
}

static uint32_t get_wb_age(uint32_t set, uint32_t way)
{
    return (state[set].wb_age >> (2 * way)) & 3u;
}

static void set_wb_age(uint32_t set, uint32_t way, uint32_t age)
{
    const uint32_t shift = 2 * way;
    const uint32_t mask = 3u << shift;
    state[set].wb_age = (state[set].wb_age & ~mask) | ((age & 3u) << shift);
}

static void age_writeback_history(uint32_t set)
{
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        uint32_t age = get_wb_age(set, way);
        if (age < 3)
            set_wb_age(set, way, age + 1);
    }
}

static void update_plru(uint32_t set, uint32_t way)
{
    uint32_t node = 0;
    for (uint32_t depth = 0; depth < 4; ++depth) {
        const uint32_t direction = (way >> (3 - depth)) & 1u;
        const uint16_t mask = static_cast<uint16_t>(1u << node);
        if (direction == 0)
            state[set].plru |= mask;
        else
            state[set].plru &= static_cast<uint16_t>(~mask);
        node = 2 * node + 1 + direction;
    }
}

static uint32_t plru_victim(uint32_t set)
{
    uint32_t node = 0;
    uint32_t way = 0;
    for (uint32_t depth = 0; depth < 4; ++depth) {
        const uint32_t direction = (state[set].plru >> node) & 1u;
        way = (way << 1) | direction;
        node = 2 * node + 1 + direction;
    }
    return way;
}

static uint32_t plru_distance(uint32_t set, uint32_t way)
{
    uint32_t node = 0;
    uint32_t distance = 0;
    for (uint32_t depth = 0; depth < 4; ++depth) {
        const uint32_t direction = (way >> (3 - depth)) & 1u;
        const uint32_t preferred = (state[set].plru >> node) & 1u;
        if (direction != preferred)
            ++distance;
        node = 2 * node + 1 + direction;
    }
    return distance;
}

static void reduce_confidence(uint32_t set)
{
    if (state[set].confidence != 0)
        --state[set].confidence;
    if (state[set].confidence == 0) {
        state[set].source = 0;
        state[set].destination = 0;
    }
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        state[set].plru = 0;
        state[set].source = 0;
        state[set].destination = 0;
        state[set].last_writeback_fp = 0;
        state[set].wb_age = 0;
        state[set].confidence = 0;
        state[set].demand_count = 0;
        state[set].have_last_writeback = 0;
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

    const uint32_t base = plru_victim(set);
    if (!state[set].have_last_writeback || state[set].confidence < 3 ||
        fingerprint(current_set[base].tag) != state[set].destination)
        return base;

    // Preserve the predicted successor. Among the remaining lines, prefer
    // one with the oldest observed writeback-hit history; use PLRU proximity
    // only to break ties.
    uint32_t best = base;
    uint32_t best_age = 0;
    uint32_t best_distance = 5;
    bool found = false;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (fingerprint(current_set[way].tag) == state[set].destination)
            continue;

        const uint32_t age = get_wb_age(set, way);
        const uint32_t distance = plru_distance(set, way);
        if (!found || age > best_age ||
            (age == best_age && distance < best_distance)) {
            best = way;
            best_age = age;
            best_distance = distance;
            found = true;
        }
    }

    return found ? best : base;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;

    if (way < LLC_WAYS) {
        update_plru(set, way);
        age_writeback_history(set);
        if (!hit)
            set_wb_age(set, way, 3);
    }

    if (type == WRITEBACK) {
        if (!hit) {
            reduce_confidence(set);
            state[set].have_last_writeback = 0;
            state[set].demand_count = 0;
            return;
        }

        const uint16_t current = fingerprint(paddr >> 17);
        if (way < LLC_WAYS)
            set_wb_age(set, way, 0);

        if (state[set].have_last_writeback) {
            const uint16_t source = state[set].last_writeback_fp;
            if (state[set].confidence == 0 || state[set].source != source) {
                state[set].source = source;
                state[set].destination = current;
                state[set].confidence = 1;
            } else if (state[set].destination == current) {
                if (state[set].confidence < 7)
                    ++state[set].confidence;
            } else {
                // Replace a stale target immediately rather than requiring
                // multiple contrary observations to drain its confidence.
                state[set].destination = current;
                state[set].confidence = 1;
            }
        }

        state[set].last_writeback_fp = current;
        state[set].have_last_writeback = 1;
        state[set].demand_count = 0;
        return;
    }

    if (state[set].demand_count < 8)
        ++state[set].demand_count;
    if (state[set].demand_count == 8) {
        reduce_confidence(set);
        state[set].demand_count = 0;
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}