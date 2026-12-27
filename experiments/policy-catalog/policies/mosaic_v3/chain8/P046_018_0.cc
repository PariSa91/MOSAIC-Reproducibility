#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define LINKS_PER_SET 4
#define EVENT_WINDOW 16

// Each 16-bit link encodes two 4-bit way IDs, a 3-bit weight, and validity.
static uint16_t links[LLC_SETS][LINKS_PER_SET];

// Per-set bounded alternation detector and rotating tie-break pointer.
static uint8_t detector_flags[LLC_SETS]; // bit 0: seed valid, bit 1: candidate valid
static uint8_t seed_way[LLC_SETS];
static uint8_t candidate_a[LLC_SETS];
static uint8_t candidate_b[LLC_SETS];
static uint8_t last_endpoint[LLC_SETS];
static uint8_t candidate_age[LLC_SETS];
static uint8_t rotating_pointer[LLC_SETS];

static const uint16_t LINK_VALID = 0x8000u;

static bool candidate_valid(uint32_t set)
{
    return (detector_flags[set] & 0x02u) != 0;
}

static bool seed_valid(uint32_t set)
{
    return (detector_flags[set] & 0x01u) != 0;
}

static void clear_candidate(uint32_t set)
{
    detector_flags[set] &= (uint8_t)~0x02u;
    candidate_age[set] = 0;
}

static void set_seed(uint32_t set, uint32_t way)
{
    seed_way[set] = (uint8_t)way;
    detector_flags[set] |= 0x01u;
}

static uint32_t link_a(uint16_t entry)
{
    return entry & 0x0fu;
}

static uint32_t link_b(uint16_t entry)
{
    return (entry >> 4) & 0x0fu;
}

static uint32_t link_weight(uint16_t entry)
{
    return (entry >> 8) & 0x07u;
}

static uint16_t make_link(uint32_t a, uint32_t b, uint32_t weight)
{
    if (a > b) {
        const uint32_t tmp = a;
        a = b;
        b = tmp;
    }
    return (uint16_t)(LINK_VALID | (a & 0x0fu) | ((b & 0x0fu) << 4) |
                      ((weight & 0x07u) << 8));
}

static void add_or_strengthen_link(uint32_t set, uint32_t first, uint32_t second)
{
    if (first == second)
        return;

    uint32_t a = first;
    uint32_t b = second;
    if (a > b) {
        const uint32_t tmp = a;
        a = b;
        b = tmp;
    }

    for (uint32_t i = 0; i < LINKS_PER_SET; ++i) {
        const uint16_t entry = links[set][i];
        if ((entry & LINK_VALID) && link_a(entry) == a && link_b(entry) == b) {
            const uint32_t weight = link_weight(entry);
            if (weight < 7)
                links[set][i] = make_link(a, b, weight + 1);
            return;
        }
    }

    uint32_t slot = LINKS_PER_SET;
    for (uint32_t i = 0; i < LINKS_PER_SET; ++i) {
        if ((links[set][i] & LINK_VALID) == 0) {
            slot = i;
            break;
        }
    }

    if (slot == LINKS_PER_SET) {
        slot = 0;
        uint32_t weakest = link_weight(links[set][0]);
        for (uint32_t i = 1; i < LINKS_PER_SET; ++i) {
            const uint32_t weight = link_weight(links[set][i]);
            if (weight < weakest) {
                weakest = weight;
                slot = i;
            }
        }
    }

    links[set][slot] = make_link(a, b, 1);
}

static void clear_links_for_way(uint32_t set, uint32_t way)
{
    for (uint32_t i = 0; i < LINKS_PER_SET; ++i) {
        const uint16_t entry = links[set][i];
        if ((entry & LINK_VALID) &&
            (link_a(entry) == way || link_b(entry) == way))
            links[set][i] = 0;
    }
}

static void clear_detector_for_filled_way(uint32_t set, uint32_t way)
{
    if (candidate_valid(set) &&
        (candidate_a[set] == way || candidate_b[set] == way))
        clear_candidate(set);

    if (seed_valid(set) && seed_way[set] == way)
        detector_flags[set] &= (uint8_t)~0x01u;
}

static void observe_set_access(uint32_t set, uint32_t way)
{
    if (candidate_valid(set)) {
        if (candidate_age[set] >= EVENT_WINDOW) {
            clear_candidate(set);
            detector_flags[set] &= (uint8_t)~0x01u;
        } else {
            ++candidate_age[set];
        }
    }

    if (candidate_valid(set)) {
        if (way == candidate_a[set] || way == candidate_b[set]) {
            if (way == last_endpoint[set]) {
                // A repeated endpoint breaks the alternating pattern.
                clear_candidate(set);
                set_seed(set, way);
            } else {
                // The opposite endpoint appeared: record one alternating recurrence.
                add_or_strengthen_link(set, candidate_a[set], candidate_b[set]);
                last_endpoint[set] = (uint8_t)way;
                candidate_age[set] = 0;
            }
        }
        // Other ways may occur between endpoints; the bounded event age still advances.
        return;
    }

    if (!seed_valid(set)) {
        set_seed(set, way);
        return;
    }

    if (seed_way[set] != way) {
        candidate_a[set] = seed_way[set];
        candidate_b[set] = (uint8_t)way;
        last_endpoint[set] = (uint8_t)way;
        candidate_age[set] = 0;
        detector_flags[set] = (uint8_t)((detector_flags[set] & (uint8_t)~0x01u) | 0x02u);
    } else {
        seed_way[set] = (uint8_t)way;
    }
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        detector_flags[set] = 0;
        seed_way[set] = 0;
        candidate_a[set] = 0;
        candidate_b[set] = 0;
        last_endpoint[set] = 0;
        candidate_age[set] = 0;
        rotating_pointer[set] = 0;
        for (uint32_t i = 0; i < LINKS_PER_SET; ++i)
            links[set][i] = 0;
    }
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    uint8_t degree[LLC_WAYS] = {0};
    for (uint32_t i = 0; i < LINKS_PER_SET; ++i) {
        const uint16_t entry = links[set][i];
        if (entry & LINK_VALID) {
            const uint8_t weight = (uint8_t)link_weight(entry);
            degree[link_a(entry)] = (uint8_t)(degree[link_a(entry)] + weight);
            degree[link_b(entry)] = (uint8_t)(degree[link_b(entry)] + weight);
        }
    }

    uint32_t victim = rotating_pointer[set] & 0x0fu;
    uint32_t lowest_degree = degree[victim];
    for (uint32_t offset = 1; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (rotating_pointer[set] + offset) & 0x0fu;
        if (degree[way] < lowest_degree) {
            victim = way;
            lowest_degree = degree[way];
        }
    }

    rotating_pointer[set] = (uint8_t)((victim + 1) & 0x0fu);
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    // Bypassed requests do not correspond to a resident way.
    if (way >= LLC_WAYS)
        return;

    if (!hit) {
        clear_links_for_way(set, way);
        clear_detector_for_filled_way(set, way);
    }

    // All resident accesses, including writebacks, are temporal co-occurrence events.
    observe_set_access(set, way);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}