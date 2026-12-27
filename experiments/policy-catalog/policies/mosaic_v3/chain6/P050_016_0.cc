#include "../inc/champsim_crc2.h"

#include <stdint.h>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define INVALID_FP 0xFFFFu

struct SetState {
    uint32_t demand_hits; // Sixteen packed 2-bit counters.
    uint16_t plru;
    uint16_t source;
    uint16_t destination_a;
    uint16_t destination_b;
    uint16_t last_writeback_fp;
    // [1:0] and [3:2]: successor counts; [5:4]: source confidence;
    // [9:6]: per-set access epoch used to decay demand-hit evidence.
    uint16_t meta;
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
    return static_cast<uint16_t>(tag & 0x7FFFu);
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

static uint32_t successor_a_count(uint32_t set)
{
    return state[set].meta & 3u;
}

static uint32_t successor_b_count(uint32_t set)
{
    return (state[set].meta >> 2) & 3u;
}

static uint32_t source_confidence(uint32_t set)
{
    return (state[set].meta >> 4) & 3u;
}

static void set_successor_counts(uint32_t set, uint32_t a, uint32_t b)
{
    state[set].meta = static_cast<uint16_t>((state[set].meta & ~0x000Fu) |
                                            (a & 3u) | ((b & 3u) << 2));
}

static void set_source_confidence(uint32_t set, uint32_t confidence)
{
    state[set].meta = static_cast<uint16_t>((state[set].meta & ~0x0030u) |
                                            ((confidence & 3u) << 4));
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

static void reset_transition_model(uint32_t set, uint16_t source, uint16_t destination)
{
    SetState &s = state[set];
    s.source = source;
    s.destination_a = destination;
    s.destination_b = INVALID_FP;
    // Keep the access epoch in bits [9:6], clear counts and confidence.
    s.meta &= 0x03C0u;
    set_successor_counts(set, 1, 0);
    set_source_confidence(set, 1);
}

static void train_transition(uint32_t set, uint16_t previous, uint16_t current)
{
    SetState &s = state[set];
    uint32_t confidence = source_confidence(set);

    if (confidence == 0) {
        reset_transition_model(set, previous, current);
        return;
    }

    if (previous != s.source) {
        --confidence;
        set_source_confidence(set, confidence);
        if (confidence == 0)
            reset_transition_model(set, previous, current);
        return;
    }

    if (confidence < 3)
        set_source_confidence(set, confidence + 1);

    uint32_t count_a = successor_a_count(set);
    uint32_t count_b = successor_b_count(set);

    if (current == s.destination_a) {
        if (count_a < 3)
            ++count_a;
    } else if (current == s.destination_b) {
        if (count_b < 3)
            ++count_b;
    } else if (count_a == 0) {
        s.destination_a = current;
        count_a = 1;
    } else if (count_b == 0) {
        s.destination_b = current;
        count_b = 1;
    } else {
        // Misra-Gries-style decrement retains two recurring outcomes while
        // allowing a persistent new outcome to take the place of a stale one.
        --count_a;
        --count_b;
        if (count_a == 0) {
            s.destination_a = current;
            count_a = 1;
        } else if (count_b == 0) {
            s.destination_b = current;
            count_b = 1;
        }
    }

    set_successor_counts(set, count_a, count_b);
}

static void age_demand_reuse(uint32_t set)
{
    uint32_t epoch = (state[set].meta >> 6) & 0xFu;
    epoch = (epoch + 1) & 0xFu;
    state[set].meta = static_cast<uint16_t>((state[set].meta & ~0x03C0u) |
                                            (epoch << 6));
    if (epoch != 0)
        return;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        set_demand_hits(set, way, get_demand_hits(set, way) >> 1);
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        state[set].demand_hits = 0;
        state[set].plru = 0;
        state[set].source = INVALID_FP;
        state[set].destination_a = INVALID_FP;
        state[set].destination_b = INVALID_FP;
        state[set].last_writeback_fp = INVALID_FP;
        state[set].meta = 0;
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
    const uint32_t count_a = successor_a_count(set);
    const uint32_t count_b = successor_b_count(set);

    // Only use the transition model when its source is the current writeback
    // context and it has repeated support. Either frequent successor may be
    // shielded, rather than assuming every source has one fixed successor.
    const bool context_valid =
        source_confidence(set) >= 2 && s.source != INVALID_FP &&
        s.last_writeback_fp == s.source;
    const bool protect_a = context_valid && count_a >= 2;
    const bool protect_b = context_valid && count_b >= 2;

    if (!protect_a && !protect_b)
        return base;

    const uint16_t base_fp = fingerprint(current_set[base].tag);
    if (!((protect_a && base_fp == s.destination_a) ||
          (protect_b && base_fp == s.destination_b)))
        return base;

    uint32_t best = LLC_WAYS;
    uint32_t best_demand_hits = 4;
    uint32_t best_distance = 5;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint16_t fp = fingerprint(current_set[way].tag);
        if ((protect_a && fp == s.destination_a) ||
            (protect_b && fp == s.destination_b))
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

    age_demand_reuse(set);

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
        state[set].last_writeback_fp = INVALID_FP;
        return;
    }

    const uint16_t current = fingerprint(paddr >> 17);
    if (state[set].last_writeback_fp != INVALID_FP)
        train_transition(set, state[set].last_writeback_fp, current);

    state[set].last_writeback_fp = current;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}