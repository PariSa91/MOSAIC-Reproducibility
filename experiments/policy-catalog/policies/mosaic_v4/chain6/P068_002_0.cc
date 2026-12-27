#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define TRANSITION_CLASSES 128
#define WB_CHAIN_WEIGHT 3

// Two transition memberships and a compact identity check per resident line.
static uint8_t incoming_class[LLC_SETS][LLC_WAYS];
static uint8_t outgoing_class[LLC_SETS][LLC_WAYS];
static uint8_t line_fingerprint[LLC_SETS][LLC_WAYS];

// Shared support across all sets: successful demand-chain endpoints and
// writeback hits, respectively.
static uint8_t demand_support[TRANSITION_CLASSES];
static uint8_t writeback_support[TRANSITION_CLASSES];
static uint8_t tie_cursor[LLC_SETS];

static uint64_t previous_demand_line;
static uint32_t previous_demand_set;
static uint32_t previous_demand_way;
static uint8_t previous_demand_fingerprint;
static uint8_t previous_demand_was_hit;
static uint8_t have_previous_demand;

static uint8_t fingerprint(uint64_t line)
{
    line ^= line >> 33;
    line *= 0xff51afd7ed558ccdULL;
    line ^= line >> 33;
    line *= 0xc4ceb9fe1a85ec53ULL;
    line ^= line >> 33;
    return static_cast<uint8_t>(line);
}

static uint8_t get_transition_class(uint64_t from_line, uint64_t to_line)
{
    // Keep short signed deltas distinct; fold longer deltas into shared
    // buckets so that non-local transitions still provide usable evidence.
    if (to_line >= from_line) {
        const uint64_t delta = to_line - from_line;
        if (delta <= 31)
            return static_cast<uint8_t>(31 + delta);

        uint64_t x = delta ^ (delta >> 17) ^ (delta >> 37);
        x *= 0x9e3779b97f4a7c15ULL;
        x ^= x >> 29;
        return static_cast<uint8_t>(63 + (x & 63));
    }

    const uint64_t delta = from_line - to_line;
    if (delta <= 31)
        return static_cast<uint8_t>(31 - delta);

    uint64_t x = delta ^ (delta >> 17) ^ (delta >> 37) ^ 0xd6e8feb86659fd93ULL;
    x *= 0x9e3779b97f4a7c15ULL;
    x ^= x >> 29;
    return static_cast<uint8_t>(63 + (x & 63));
}

static void increment_saturating(uint8_t &value)
{
    if (value != 255)
        ++value;
}

static void add_line_support(uint32_t set, uint32_t way, bool writeback)
{
    const uint8_t first = incoming_class[set][way];
    const uint8_t second = outgoing_class[set][way];

    if (first < TRANSITION_CLASSES) {
        if (writeback)
            increment_saturating(writeback_support[first]);
        else
            increment_saturating(demand_support[first]);
    }
    if (second < TRANSITION_CLASSES && second != first) {
        if (writeback)
            increment_saturating(writeback_support[second]);
        else
            increment_saturating(demand_support[second]);
    }
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        tie_cursor[set] = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            incoming_class[set][way] = 0xff;
            outgoing_class[set][way] = 0xff;
            line_fingerprint[set][way] = 0;
        }
    }

    for (uint32_t i = 0; i < TRANSITION_CLASSES; ++i) {
        demand_support[i] = 0;
        writeback_support[i] = 0;
    }

    previous_demand_line = 0;
    previous_demand_set = 0;
    previous_demand_way = 0;
    previous_demand_fingerprint = 0;
    previous_demand_was_hit = 0;
    have_previous_demand = 0;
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

    uint32_t victim = 0;
    uint32_t lowest_value = 0xffffffffU;
    const uint32_t start = tie_cursor[set] % LLC_WAYS;

    for (uint32_t step = 0; step < LLC_WAYS; ++step) {
        const uint32_t way = (start + step) % LLC_WAYS;
        const uint8_t first = incoming_class[set][way];
        const uint8_t second = outgoing_class[set][way];
        uint32_t value = 0;

        if (first < TRANSITION_CLASSES)
            value += static_cast<uint32_t>(demand_support[first]) +
                     WB_CHAIN_WEIGHT * static_cast<uint32_t>(writeback_support[first]);
        if (second < TRANSITION_CLASSES && second != first)
            value += static_cast<uint32_t>(demand_support[second]) +
                     WB_CHAIN_WEIGHT * static_cast<uint32_t>(writeback_support[second]);

        if (value < lowest_value) {
            lowest_value = value;
            victim = way;
        }
    }

    tie_cursor[set] = static_cast<uint8_t>((victim + 1) % LLC_WAYS);
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;

    if (way >= LLC_WAYS || set >= LLC_SETS)
        return;

    const uint64_t line = paddr >> 6;

    if (type == 3) { // WRITEBACK
        if (hit)
            add_line_support(set, way, true);
        return;
    }

    if (type != 0 && type != 1)
        return;

    const uint8_t current_fingerprint = fingerprint(line);
    uint8_t transition = 0xff;

    if (have_previous_demand) {
        transition = get_transition_class(previous_demand_line, line);

        // Record this observed outgoing link on the prior endpoint if its way
        // still contains that line. The fingerprint prevents most stale-way
        // associations after replacement.
        if (previous_demand_was_hit &&
            line_fingerprint[previous_demand_set][previous_demand_way] == previous_demand_fingerprint)
            outgoing_class[previous_demand_set][previous_demand_way] = transition;

        // A transition earns demand support only when its current endpoint hits.
        if (hit)
            increment_saturating(demand_support[transition]);
    }

    if (!hit) {
        incoming_class[set][way] = 0xff;
        outgoing_class[set][way] = 0xff;
        line_fingerprint[set][way] = current_fingerprint;
    } else {
        if (transition < TRANSITION_CLASSES)
            incoming_class[set][way] = transition;
        line_fingerprint[set][way] = current_fingerprint;
    }

    previous_demand_line = line;
    previous_demand_set = set;
    previous_demand_way = way;
    previous_demand_fingerprint = current_fingerprint;
    previous_demand_was_hit = hit ? 1 : 0;
    have_previous_demand = 1;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}