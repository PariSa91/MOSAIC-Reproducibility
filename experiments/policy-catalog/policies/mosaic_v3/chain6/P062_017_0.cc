#include "../inc/champsim_crc2.h"

#include <stdint.h>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define EDGE_COUNT 3

struct SetState {
    uint32_t demand_hits;       // Sixteen packed 2-bit counters.
    uint16_t plru;              // Tree-PLRU state.
    uint8_t last_writeback_fp;
    uint8_t have_last_writeback;
    uint8_t edge_source[EDGE_COUNT];
    uint8_t edge_destination[EDGE_COUNT];
    uint16_t edge_weights;      // Three packed 4-bit saturating weights.
};

static SetState state[LLC_SETS];
static_assert(sizeof(SetState) <= 16, "Replacement metadata exceeds 32 KiB");

static uint8_t fingerprint(uint64_t tag)
{
    tag ^= tag >> 33;
    tag *= 0xff51afd7ed558ccdULL;
    tag ^= tag >> 33;
    tag *= 0xc4ceb9fe1a85ec53ULL;
    tag ^= tag >> 33;
    return static_cast<uint8_t>(tag);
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

static uint32_t get_edge_weight(uint32_t set, uint32_t edge)
{
    return (state[set].edge_weights >> (4 * edge)) & 0xFu;
}

static void set_edge_weight(uint32_t set, uint32_t edge, uint32_t weight)
{
    const uint32_t shift = 4 * edge;
    const uint16_t mask = static_cast<uint16_t>(0xFu << shift);
    state[set].edge_weights = static_cast<uint16_t>(
        (state[set].edge_weights & static_cast<uint16_t>(~mask)) |
        static_cast<uint16_t>((weight & 0xFu) << shift));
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

static void train_edge(uint32_t set, uint8_t source, uint8_t destination)
{
    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        const uint32_t weight = get_edge_weight(set, edge);
        if (weight != 0 && state[set].edge_source[edge] == source &&
            state[set].edge_destination[edge] == destination) {
            if (weight < 15)
                set_edge_weight(set, edge, weight + 1);
            return;
        }
    }

    // Decay the compact edge table when a new route is observed. Reuse an
    // entry once its support reaches zero; otherwise replace the weakest one.
    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        const uint32_t weight = get_edge_weight(set, edge);
        if (weight != 0)
            set_edge_weight(set, edge, weight - 1);
    }

    uint32_t target = EDGE_COUNT;
    uint32_t weakest_weight = 16;
    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        const uint32_t weight = get_edge_weight(set, edge);
        if (weight == 0) {
            target = edge;
            break;
        }
        if (weight < weakest_weight) {
            weakest_weight = weight;
            target = edge;
        }
    }

    if (target < EDGE_COUNT) {
        state[set].edge_source[target] = source;
        state[set].edge_destination[target] = destination;
        set_edge_weight(set, target, 1);
    }
}

static uint32_t transition_cut_cost(uint32_t set, uint8_t resident_fp)
{
    uint32_t cost = 0;
    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        const uint32_t weight = get_edge_weight(set, edge);
        if (weight == 0)
            continue;
        // Removing a region cuts any learned route entering or leaving it.
        // Count a self-edge once, since it is a single stored transition.
        if (state[set].edge_source[edge] == resident_fp ||
            state[set].edge_destination[edge] == resident_fp)
            cost += weight;
    }
    return cost;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        state[set].demand_hits = 0;
        state[set].plru = 0;
        state[set].last_writeback_fp = 0;
        state[set].have_last_writeback = 0;
        state[set].edge_weights = 0;
        for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
            state[set].edge_source[edge] = 0;
            state[set].edge_destination[edge] = 0;
        }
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

    uint32_t best = 0;
    uint32_t best_cost = UINT32_MAX;
    uint32_t best_distance = UINT32_MAX;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint8_t resident_fp = fingerprint(current_set[way].tag);
        const uint32_t cost = get_demand_hits(set, way) +
                              transition_cut_cost(set, resident_fp);
        const uint32_t distance = plru_distance(set, way);
        if (cost < best_cost || (cost == best_cost && distance < best_distance)) {
            best = way;
            best_cost = cost;
            best_distance = distance;
        }
    }

    return best;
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

        if (!hit)
            set_demand_hits(set, way, 0);
        else if ((type == LOAD || type == RFO) && get_demand_hits(set, way) < 3)
            set_demand_hits(set, way, get_demand_hits(set, way) + 1);
    }

    if (type != WRITEBACK)
        return;

    if (!hit) {
        state[set].have_last_writeback = 0;
        return;
    }

    const uint8_t current = fingerprint(paddr >> 17);
    if (state[set].have_last_writeback)
        train_edge(set, state[set].last_writeback_fp, current);

    state[set].last_writeback_fp = current;
    state[set].have_last_writeback = 1;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}