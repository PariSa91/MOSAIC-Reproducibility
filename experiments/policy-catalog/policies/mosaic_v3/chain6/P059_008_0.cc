#include "../inc/champsim_crc2.h"

#include <stdint.h>

#define LLC_SETS 2048
#define LLC_WAYS 16

// Exactly 16 bytes per set: packed demand-hit counters, PLRU bits, three
// 24-bit fingerprints, and confidence/context-valid state.
struct SetState {
    uint32_t demand_hits;
    uint16_t plru;
    uint8_t fingerprints[9]; // source, destination, most recent WB-hit tag
    uint8_t confidence_state; // bit 7: have last WB hit; bits 0..6: confidence
};

static SetState state[LLC_SETS];
static_assert(sizeof(SetState) == 16, "Replacement metadata must be 32 KiB");

static uint32_t get_fp(uint32_t set, uint32_t index)
{
    const uint32_t offset = index * 3;
    return static_cast<uint32_t>(state[set].fingerprints[offset]) |
           (static_cast<uint32_t>(state[set].fingerprints[offset + 1]) << 8) |
           (static_cast<uint32_t>(state[set].fingerprints[offset + 2]) << 16);
}

static void set_fp(uint32_t set, uint32_t index, uint32_t value)
{
    const uint32_t offset = index * 3;
    state[set].fingerprints[offset] = static_cast<uint8_t>(value);
    state[set].fingerprints[offset + 1] = static_cast<uint8_t>(value >> 8);
    state[set].fingerprints[offset + 2] = static_cast<uint8_t>(value >> 16);
}

static uint32_t fingerprint(uint64_t tag)
{
    tag ^= tag >> 33;
    tag *= 0xff51afd7ed558ccdULL;
    tag ^= tag >> 33;
    tag *= 0xc4ceb9fe1a85ec53ULL;
    tag ^= tag >> 33;
    return static_cast<uint32_t>(tag) & 0x00ffffffu;
}

static uint32_t confidence(uint32_t set)
{
    return state[set].confidence_state & 0x7fu;
}

static bool have_last_writeback(uint32_t set)
{
    return (state[set].confidence_state & 0x80u) != 0;
}

static void set_confidence(uint32_t set, uint32_t value)
{
    state[set].confidence_state = (state[set].confidence_state & 0x80u) |
                                  static_cast<uint8_t>(value & 0x7fu);
}

static void set_have_last_writeback(uint32_t set, bool value)
{
    if (value)
        state[set].confidence_state |= 0x80u;
    else
        state[set].confidence_state &= 0x7fu;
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

static void train_transition(uint32_t set, uint32_t previous, uint32_t current)
{
    const uint32_t conf = confidence(set);
    if (conf == 0) {
        set_fp(set, 0, previous);
        set_fp(set, 1, current);
        set_confidence(set, 1);
        return;
    }

    // Evidence from another source is not evidence against this conditional
    // transition. Only a different successor observed from the learned source
    // weakens the prediction; exhausted evidence is replaced by that sample.
    if (previous != get_fp(set, 0))
        return;

    if (current == get_fp(set, 1)) {
        if (conf < 7)
            set_confidence(set, conf + 1);
        return;
    }

    if (conf > 0)
        set_confidence(set, conf - 1);
    if (confidence(set) == 0) {
        set_fp(set, 0, previous);
        set_fp(set, 1, current);
        set_confidence(set, 1);
    }
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        state[set].demand_hits = 0;
        state[set].plru = 0;
        for (uint32_t i = 0; i < 9; ++i)
            state[set].fingerprints[i] = 0;
        state[set].confidence_state = 0;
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
    const uint32_t destination = get_fp(set, 1);

    if (!have_last_writeback(set) || confidence(set) < 2 ||
        get_fp(set, 2) != get_fp(set, 0) ||
        fingerprint(current_set[base].tag) != destination)
        return base;

    // Shield the predicted writeback-hit successor only when it would be the
    // PLRU victim. Choose the alternative with least observed demand reuse.
    uint32_t best = LLC_WAYS;
    uint32_t best_demand_hits = 4;
    uint32_t best_distance = 5;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (fingerprint(current_set[way].tag) == destination)
            continue;
        const uint32_t hits = get_demand_hits(set, way);
        const uint32_t distance = plru_distance(set, way);
        if (best == LLC_WAYS || hits < best_demand_hits ||
            (hits == best_demand_hits && distance < best_distance)) {
            best = way;
            best_demand_hits = hits;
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
        set_have_last_writeback(set, false);
        return;
    }

    const uint32_t current = fingerprint(paddr >> 17);
    if (have_last_writeback(set))
        train_transition(set, get_fp(set, 2), current);
    set_fp(set, 2, current);
    set_have_last_writeback(set, true);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}