#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define SUPPORT_LINKS 4
#define COACCESS_EPOCH 2048
#define WRITEBACK_GRACE 2

// A symmetric 64 x 64 graph, stored as two 4-bit counters per byte.
static uint8_t coaccess_graph[64 * 64 / 2];
static uint32_t demand_events;

// The most recent demand-sector observations form the short episode.
static uint8_t recent_sectors[8];
static uint8_t recent_count;
static uint8_t recent_next;

// Two-bit, per-line writeback grace metadata: 8 KiB total.
static uint8_t writeback_grace[LLC_SETS * LLC_WAYS / 4];
static uint32_t tie_cursor;

static uint8_t graph_get(uint32_t a, uint32_t b)
{
    uint32_t index = a * 64U + b;
    uint32_t shift = (index & 1U) * 4U;
    return (uint8_t)((coaccess_graph[index >> 1] >> shift) & 0x0FU);
}

static void graph_increment(uint32_t a, uint32_t b)
{
    if (a == b)
        return;

    uint32_t index = a * 64U + b;
    uint32_t shift = (index & 1U) * 4U;
    uint8_t value = (uint8_t)((coaccess_graph[index >> 1] >> shift) & 0x0FU);
    if (value < 15U) {
        uint8_t mask = (uint8_t)(0x0FU << shift);
        coaccess_graph[index >> 1] = (uint8_t)((coaccess_graph[index >> 1] & (uint8_t)~mask) |
                                               ((value + 1U) << shift));
    }
}

static uint8_t get_grace(uint32_t set, uint32_t way)
{
    uint32_t line = set * LLC_WAYS + way;
    uint32_t shift = (line & 3U) * 2U;
    return (uint8_t)((writeback_grace[line >> 2] >> shift) & 0x03U);
}

static void set_grace(uint32_t set, uint32_t way, uint8_t value)
{
    uint32_t line = set * LLC_WAYS + way;
    uint32_t shift = (line & 3U) * 2U;
    uint8_t mask = (uint8_t)(0x03U << shift);
    writeback_grace[line >> 2] = (uint8_t)((writeback_grace[line >> 2] & (uint8_t)~mask) |
                                           ((value & 0x03U) << shift));
}

static void observe_demand_sector(uint32_t sector)
{
    uint64_t seen = 0;

    // Count each prior sector at most once for this observation.
    for (uint32_t i = 0; i < recent_count; i++) {
        uint32_t pos = (recent_next + 8U - recent_count + i) & 7U;
        uint32_t other = recent_sectors[pos];
        uint64_t bit = 1ULL << other;
        if (other != sector && (seen & bit) == 0) {
            graph_increment(sector, other);
            graph_increment(other, sector);
            seen |= bit;
        }
    }

    recent_sectors[recent_next] = (uint8_t)sector;
    recent_next = (uint8_t)((recent_next + 1U) & 7U);
    if (recent_count < 8U)
        recent_count++;

    demand_events++;
    if (demand_events >= COACCESS_EPOCH) {
        // Periodic decay lets the shared graph adapt to changing phases.
        for (uint32_t i = 0; i < 64U * 64U / 2U; i++) {
            uint8_t lo = (uint8_t)(coaccess_graph[i] & 0x0FU);
            uint8_t hi = (uint8_t)((coaccess_graph[i] >> 4) & 0x0FU);
            coaccess_graph[i] = (uint8_t)((hi >> 1) << 4 | (lo >> 1));
        }
        demand_events = 0;
    }
}

static uint32_t sector_support(uint32_t sector)
{
    uint8_t strongest[64];
    uint32_t count = 0;

    for (uint32_t other = 0; other < 64U; other++) {
        if (other == sector)
            continue;
        uint8_t value = graph_get(sector, other);
        if (count < SUPPORT_LINKS) {
            uint32_t pos = count++;
            strongest[pos] = value;
            while (pos > 0 && strongest[pos] > strongest[pos - 1]) {
                uint8_t tmp = strongest[pos];
                strongest[pos] = strongest[pos - 1];
                strongest[pos - 1] = tmp;
                pos--;
            }
        } else if (value > strongest[count - 1]) {
            uint32_t pos = count - 1;
            strongest[pos] = value;
            while (pos > 0 && strongest[pos] > strongest[pos - 1]) {
                uint8_t tmp = strongest[pos];
                strongest[pos] = strongest[pos - 1];
                strongest[pos - 1] = tmp;
                pos--;
            }
        }
    }

    uint32_t support = 0;
    for (uint32_t i = 0; i < count; i++)
        support += strongest[i];
    return support;
}

void InitReplacementState()
{
    cout << "Initialize Demand Sector Co-Access Graph replacement state" << endl;

    for (uint32_t i = 0; i < 64U * 64U / 2U; i++)
        coaccess_graph[i] = 0;
    for (uint32_t i = 0; i < LLC_SETS * LLC_WAYS / 4; i++)
        writeback_grace[i] = 0;
    for (uint32_t i = 0; i < 8U; i++)
        recent_sectors[i] = 0;

    demand_events = 0;
    recent_count = 0;
    recent_next = 0;
    tie_cursor = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set, uint64_t PC, uint64_t paddr, uint32_t type)
{
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        if (!current_set[way].valid)
            return way;
    }

    uint8_t has_unprotected = 0;
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        if (get_grace(set, way) == 0)
            has_unprotected = 1;
    }

    uint32_t victim = 0;
    uint32_t lowest_support = 0xFFFFFFFFU;
    uint32_t start = tie_cursor & (LLC_WAYS - 1U);

    for (uint32_t offset = 0; offset < LLC_WAYS; offset++) {
        uint32_t way = (start + offset) & (LLC_WAYS - 1U);
        if (has_unprotected && get_grace(set, way) != 0)
            continue;

        // full_addr is a byte address; sector is the line offset in its page.
        uint32_t sector = (uint32_t)((current_set[way].full_addr >> 6) & 0x3FU);
        uint32_t support = sector_support(sector);
        if (support < lowest_support) {
            lowest_support = support;
            victim = way;
        }
    }

    tie_cursor++;

    // Grace lasts for a small number of replacement decisions in this set.
    for (uint32_t way = 0; way < LLC_WAYS; way++) {
        uint8_t grace = get_grace(set, way);
        if (grace != 0)
            set_grace(set, way, (uint8_t)(grace - 1U));
    }

    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t victim_addr, uint32_t type, uint8_t hit)
{
    if (type == LOAD || type == RFO) {
        uint32_t sector = (uint32_t)((paddr >> 6) & 0x3FU);
        observe_demand_sector(sector);
    }

    if (way >= LLC_WAYS)
        return;

    if (!hit) {
        set_grace(set, way, type == WRITEBACK ? WRITEBACK_GRACE : 0U);
    } else if (type == WRITEBACK) {
        // This is temporary protection only; writebacks never train the graph.
        set_grace(set, way, WRITEBACK_GRACE);
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}