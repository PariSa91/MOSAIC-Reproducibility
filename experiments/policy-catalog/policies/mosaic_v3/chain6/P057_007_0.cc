#include "../inc/champsim_crc2.h"

#include <stdint.h>

#define LLC_SETS 2048
#define LLC_WAYS 16

// Exactly 16 bytes per set: packed demand counts, PLRU state, the latest
// writeback-hit fingerprint/context-valid bit, and two packed transitions.
static uint32_t demand_hits[LLC_SETS];
static uint16_t plru_state[LLC_SETS];
static uint16_t last_writeback[LLC_SETS];
static uint32_t transitions[LLC_SETS][2];
static_assert(sizeof(demand_hits) + sizeof(plru_state) + sizeof(last_writeback) +
              sizeof(transitions) == LLC_SETS * 16,
              "Replacement metadata exceeds 32 KiB");

static uint16_t fingerprint(uint64_t tag)
{
    tag ^= tag >> 33;
    tag *= 0xff51afd7ed558ccdULL;
    tag ^= tag >> 33;
    tag *= 0xc4ceb9fe1a85ec53ULL;
    tag ^= tag >> 33;
    return static_cast<uint16_t>(tag & 0x0fffU);
}

static uint32_t get_demand_hits(uint32_t set, uint32_t way)
{
    return (demand_hits[set] >> (2 * way)) & 3U;
}

static void set_demand_hits(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t shift = 2 * way;
    const uint32_t mask = 3U << shift;
    demand_hits[set] = (demand_hits[set] & ~mask) | ((value & 3U) << shift);
}

// Transition entry layout: source[11:0], destination[23:12], confidence[25:24],
// and replacement age[26]. Confidence zero denotes an invalid entry.
static uint32_t entry_source(uint32_t entry)
{
    return entry & 0x0fffU;
}

static uint32_t entry_destination(uint32_t entry)
{
    return (entry >> 12) & 0x0fffU;
}

static uint32_t entry_confidence(uint32_t entry)
{
    return (entry >> 24) & 3U;
}

static uint32_t make_entry(uint32_t source, uint32_t destination,
                           uint32_t confidence, uint32_t age)
{
    return (source & 0x0fffU) | ((destination & 0x0fffU) << 12) |
           ((confidence & 3U) << 24) | ((age & 1U) << 26);
}

static void update_plru(uint32_t set, uint32_t way)
{
    uint32_t node = 0;
    for (uint32_t depth = 0; depth < 4; ++depth) {
        const uint32_t direction = (way >> (3 - depth)) & 1U;
        const uint16_t mask = static_cast<uint16_t>(1U << node);
        if (direction == 0)
            plru_state[set] |= mask;
        else
            plru_state[set] &= static_cast<uint16_t>(~mask);
        node = 2 * node + 1 + direction;
    }
}

static uint32_t plru_victim(uint32_t set)
{
    uint32_t node = 0;
    uint32_t way = 0;
    for (uint32_t depth = 0; depth < 4; ++depth) {
        const uint32_t direction = (plru_state[set] >> node) & 1U;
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
        const uint32_t direction = (way >> (3 - depth)) & 1U;
        const uint32_t preferred = (plru_state[set] >> node) & 1U;
        if (direction != preferred)
            ++distance;
        node = 2 * node + 1 + direction;
    }
    return distance;
}

static void train_transition(uint32_t set, uint32_t source, uint32_t destination)
{
    int match = -1;
    for (uint32_t i = 0; i < 2; ++i) {
        const uint32_t entry = transitions[set][i];
        if (entry_confidence(entry) != 0 && entry_source(entry) == source) {
            match = static_cast<int>(i);
            break;
        }
    }

    if (match >= 0) {
        const uint32_t i = static_cast<uint32_t>(match);
        const uint32_t entry = transitions[set][i];
        uint32_t predicted = entry_destination(entry);
        uint32_t confidence = entry_confidence(entry);

        if (predicted == destination) {
            if (confidence < 3)
                ++confidence;
        } else if (confidence > 1) {
            // A conflicting successor weakens this source-specific prediction.
            --confidence;
        } else {
            // At low confidence, replace the stale successor immediately.
            predicted = destination;
            confidence = 1;
        }

        transitions[set][i] = make_entry(source, predicted, confidence, 1);
        transitions[set][1U - i] &= ~(1U << 26);
        return;
    }

    uint32_t slot;
    if (entry_confidence(transitions[set][0]) == 0)
        slot = 0;
    else if (entry_confidence(transitions[set][1]) == 0)
        slot = 1;
    else
        // The age bit marks the most recently trained entry.
        slot = ((transitions[set][0] >> 26) & 1U) ? 1U : 0U;

    transitions[set][slot] = make_entry(source, destination, 1, 1);
    transitions[set][1U - slot] &= ~(1U << 26);
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        demand_hits[set] = 0;
        plru_state[set] = 0;
        last_writeback[set] = 0;
        transitions[set][0] = 0;
        transitions[set][1] = 0;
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
    const uint32_t last = last_writeback[set];
    if ((last & 0x1000U) == 0)
        return base;

    const uint32_t source = last & 0x0fffU;
    uint32_t destination = 0;
    bool trusted = false;
    for (uint32_t i = 0; i < 2; ++i) {
        const uint32_t entry = transitions[set][i];
        if (entry_confidence(entry) >= 2 && entry_source(entry) == source) {
            destination = entry_destination(entry);
            trusted = true;
            break;
        }
    }

    if (!trusted || fingerprint(current_set[base].tag) != destination)
        return base;

    // Keep the predicted writeback-hit successor resident. Among alternatives,
    // prefer the least-used demand line, with PLRU-path proximity as a tie-break.
    uint32_t best = LLC_WAYS;
    uint32_t best_demand_hits = 4;
    uint32_t best_distance = 5;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (fingerprint(current_set[way].tag) == destination)
            continue;
        const uint32_t used = get_demand_hits(set, way);
        const uint32_t distance = plru_distance(set, way);
        if (best == LLC_WAYS || used < best_demand_hits ||
            (used == best_demand_hits && distance < best_distance)) {
            best = way;
            best_demand_hits = used;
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
        // A writeback miss invalidates the active context, not learned transitions.
        last_writeback[set] = 0;
        return;
    }

    const uint32_t current = fingerprint(paddr >> 17);
    if (last_writeback[set] & 0x1000U)
        train_transition(set, last_writeback[set] & 0x0fffU, current);
    last_writeback[set] = static_cast<uint16_t>(0x1000U | current);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}