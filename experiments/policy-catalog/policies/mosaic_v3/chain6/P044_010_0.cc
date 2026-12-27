#include "../inc/champsim_crc2.h"

#include <stdint.h>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define TRANSITION_FRESHNESS 32

struct SetState {
    uint32_t demand_hits; // Sixteen packed 2-bit demand-hit counters.
    uint16_t plru;
    uint16_t source;
    uint16_t destination;
    uint16_t last_writeback_fp;
    uint8_t confidence;
    uint8_t have_last_writeback;
    uint8_t context_age;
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

static uint32_t get_demand_hits(uint32_t set, uint32_t way)
{
    return (state[set].demand_hits >> (2 * way)) & 3u;
}

static void set_demand_hits(uint32_t set, uint32_t way, uint32_t count)
{
    const uint32_t shift = 2 * way;
    const uint32_t mask = 3u << shift;
    state[set].demand_hits = (state[set].demand_hits & ~mask) |
                             ((count & 3u) << shift);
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

static void train_transition(uint32_t set, uint16_t previous, uint16_t current)
{
    SetState &s = state[set];

    if (s.confidence == 0) {
        s.source = previous;
        s.destination = current;
        s.confidence = 1;
        return;
    }

    if (previous == s.source && current == s.destination) {
        if (s.confidence < 7)
            ++s.confidence;
        return;
    }

    // Decay support for a stale or contradictory transition and replace it
    // only after that support has been exhausted.
    --s.confidence;
    if (s.confidence == 0) {
        s.source = previous;
        s.destination = current;
        s.confidence = 1;
    }
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        state[set].demand_hits = 0;
        state[set].plru = 0;
        state[set].source = 0;
        state[set].destination = 0;
        state[set].last_writeback_fp = 0;
        state[set].confidence = 0;
        state[set].have_last_writeback = 0;
        state[set].context_age = 255;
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
    const SetState &s = state[set];

    // A learned destination is useful only while its source context is fresh.
    if (!s.have_last_writeback || s.context_age > TRANSITION_FRESHNESS ||
        s.confidence < 2 || s.last_writeback_fp != s.source ||
        fingerprint(current_set[base].tag) != s.destination)
        return base;

    uint32_t best = LLC_WAYS;
    uint32_t best_demand_hits = 4;
    uint32_t best_distance = 5;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (fingerprint(current_set[way].tag) == s.destination)
            continue;

        const uint32_t demand_hits = get_demand_hits(set, way);
        const uint32_t distance = plru_distance(set, way);
        if (best == LLC_WAYS || demand_hits < best_demand_hits ||
            (demand_hits == best_demand_hits && distance < best_distance)) {
            best = way;
            best_demand_hits = demand_hits;
            best_distance = distance;
        }
    }

    return best == LLC_WAYS ? base : best;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;

    SetState &s = state[set];
    if (s.context_age < 255)
        ++s.context_age;

    if (way < LLC_WAYS) {
        update_plru(set, way);

        if (!hit)
            set_demand_hits(set, way, 0);
        else if ((type == LOAD || type == RFO) && get_demand_hits(set, way) < 3)
            set_demand_hits(set, way, get_demand_hits(set, way) + 1);
    }

    if (type != WRITEBACK)
        return;

    if (!hit) {
        // A writeback miss breaks the active source context.
        s.have_last_writeback = 0;
        s.context_age = 255;
        return;
    }

    const uint16_t current = fingerprint(paddr >> 17);
    if (s.have_last_writeback)
        train_transition(set, s.last_writeback_fp, current);

    s.last_writeback_fp = current;
    s.have_last_writeback = 1;
    s.context_age = 0;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}