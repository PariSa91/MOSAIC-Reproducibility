#include "../inc/champsim_crc2.h"

#include <stdint.h>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define EDGE_COUNT 2

// Two packed 4-bit recency ranks, two directed edges, two 4-bit
// edge weights, and the previous writeback-region fingerprint.
struct SetState {
    uint32_t ranks[2];
    uint8_t edge_source[EDGE_COUNT];
    uint8_t edge_destination[EDGE_COUNT];
    uint8_t edge_weights;
    uint8_t last_writeback_fp;
};

static SetState state[LLC_SETS];
static_assert(sizeof(SetState) * LLC_SETS <= 32 * 1024,
              "Replacement metadata exceeds 32 KiB");

static uint32_t get_rank(uint32_t set, uint32_t way)
{
    const uint32_t word = way >> 3;
    const uint32_t shift = (way & 7u) * 4u;
    return (state[set].ranks[word] >> shift) & 0xFu;
}

static void set_rank(uint32_t set, uint32_t way, uint32_t rank)
{
    const uint32_t word = way >> 3;
    const uint32_t shift = (way & 7u) * 4u;
    const uint32_t mask = 0xFu << shift;
    state[set].ranks[word] = (state[set].ranks[word] & ~mask) |
                             ((rank & 0xFu) << shift);
}

static uint32_t get_edge_weight(uint32_t set, uint32_t edge)
{
    return (state[set].edge_weights >> (edge * 4u)) & 0xFu;
}

static void set_edge_weight(uint32_t set, uint32_t edge, uint32_t weight)
{
    const uint32_t shift = edge * 4u;
    const uint32_t mask = 0xFu << shift;
    state[set].edge_weights = static_cast<uint8_t>(
        (state[set].edge_weights & ~mask) | ((weight & 0xFu) << shift));
}

static uint8_t fingerprint(uint64_t region)
{
    region ^= region >> 33;
    region *= 0xff51afd7ed558ccdULL;
    region ^= region >> 33;
    region *= 0xc4ceb9fe1a85ec53ULL;
    region ^= region >> 33;
    return static_cast<uint8_t>(region);
}

static void update_recency(uint32_t set, uint32_t way)
{
    const uint32_t old_rank = get_rank(set, way);
    for (uint32_t other = 0; other < LLC_WAYS; ++other) {
        if (other == way)
            continue;
        const uint32_t rank = get_rank(set, other);
        if (rank < old_rank)
            set_rank(set, other, rank + 1);
    }
    set_rank(set, way, 0);
}

static void train_transition(uint32_t set, uint8_t source, uint8_t destination)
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

    // Age competing observations on a novel transition, then install it in
    // an empty slot or replace the weakest remaining observation.
    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        const uint32_t weight = get_edge_weight(set, edge);
        if (weight != 0)
            set_edge_weight(set, edge, weight - 1);
    }

    uint32_t target = EDGE_COUNT;
    uint32_t weakest = 16;
    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        const uint32_t weight = get_edge_weight(set, edge);
        if (weight == 0) {
            target = edge;
            break;
        }
        if (weight < weakest) {
            weakest = weight;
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
        if (weight != 0 &&
            (state[set].edge_source[edge] == resident_fp ||
             state[set].edge_destination[edge] == resident_fp))
            cost += weight;
    }
    return cost;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        state[set].ranks[0] = 0;
        state[set].ranks[1] = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            set_rank(set, way, way);
        state[set].edge_weights = 0;
        state[set].last_writeback_fp = 0;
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

    // Keep young residents out of consideration. Within the older half,
    // minimizing the learned transition cut is the primary victim rule.
    uint32_t best = LLC_WAYS;
    uint32_t best_cost = UINT32_MAX;
    uint32_t best_rank = 0;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint32_t rank = get_rank(set, way);
        if (rank < 8)
            continue;

        const uint8_t resident_fp = fingerprint(current_set[way].tag);
        const uint32_t cost = transition_cut_cost(set, resident_fp);
        if (best == LLC_WAYS || cost < best_cost ||
            (cost == best_cost && rank > best_rank)) {
            best = way;
            best_cost = cost;
            best_rank = rank;
        }
    }

    // A full set always has at least one resident in the older half.
    return best < LLC_WAYS ? best : 0;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;

    if (way < LLC_WAYS)
        update_recency(set, way);

    if (type != WRITEBACK)
        return;

    if (!hit)
        return;

    const uint8_t current = fingerprint(paddr >> 17);
    if (state[set].last_writeback_fp != 0)
        train_transition(set, state[set].last_writeback_fp, current);
    state[set].last_writeback_fp = current;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}