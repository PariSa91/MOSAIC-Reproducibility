#include "../inc/champsim_crc2.h"

#define TRANSITION_DECAY_INTERVAL 4096
#define LOCAL_PRICE_SAMPLE 8

static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;
static const uint32_t EDGE_TABLE_SIZE = 512;
static const uint32_t ADJACENCY_WINDOW = 8;

// Four bits per way: three bits of bundle support and one writeback-only bit.
static uint8_t resident_meta[LLC_SETS][8];
static uint8_t bundle_price[LLC_SETS];
static uint8_t tie_cursor[LLC_SETS];
static uint8_t supported_hits[LLC_SETS];
static uint8_t bundle_costs[LLC_SETS];
static uint8_t writeback_credit[LLC_SETS];

struct EdgeEntry {
    uint32_t key;
    uint8_t confidence;
    uint8_t valid;
    uint16_t padding;
};
static EdgeEntry edge_table[EDGE_TABLE_SIZE];

static uint64_t demand_clock;
static uint64_t previous_demand_line;
static uint64_t previous_demand_clock;
static uint8_t previous_demand_valid;

static uint8_t GetMeta(uint32_t set, uint32_t way)
{
    const uint8_t packed = resident_meta[set][way >> 1];
    if (way & 1)
        return static_cast<uint8_t>((packed >> 4) & 0x0f);
    return static_cast<uint8_t>(packed & 0x0f);
}

static void SetMeta(uint32_t set, uint32_t way, uint8_t value)
{
    uint8_t& packed = resident_meta[set][way >> 1];
    value &= 0x0f;
    if (way & 1)
        packed = static_cast<uint8_t>((packed & 0x0f) | (value << 4));
    else
        packed = static_cast<uint8_t>((packed & 0xf0) | value);
}

static uint32_t EdgeKey(uint64_t source_line, uint8_t direction)
{
    uint64_t x = source_line ^ (direction ? 0x9e3779b97f4a7c15ULL : 0xbf58476d1ce4e5b9ULL);
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return static_cast<uint32_t>(x) ^ static_cast<uint32_t>(x >> 32);
}

static uint8_t LookupEdge(uint64_t source_line, uint8_t direction)
{
    const uint32_t key = EdgeKey(source_line, direction);
    const EdgeEntry& entry = edge_table[key & (EDGE_TABLE_SIZE - 1)];
    if (entry.valid && entry.key == key)
        return entry.confidence;
    return 0;
}

static void TrainEdge(uint64_t source_line, uint8_t direction)
{
    const uint32_t key = EdgeKey(source_line, direction);
    EdgeEntry& entry = edge_table[key & (EDGE_TABLE_SIZE - 1)];
    if (!entry.valid || entry.key != key) {
        entry.key = key;
        entry.confidence = 1;
        entry.valid = 1;
    } else if (entry.confidence < 7) {
        ++entry.confidence;
    }
}

static uint8_t BundleSupport(uint64_t line)
{
    uint8_t support = 0;
    uint8_t value = LookupEdge(line, 1);
    if (value > support) support = value;
    value = LookupEdge(line, 2);
    if (value > support) support = value;
    if (line != 0) {
        value = LookupEdge(line - 1, 1);
        if (value > support) support = value;
    }
    if (line != UINT64_MAX) {
        value = LookupEdge(line + 1, 2);
        if (value > support) support = value;
    }
    return support;
}

static void DecayEdgeTable()
{
    for (uint32_t i = 0; i < EDGE_TABLE_SIZE; ++i) {
        if (!edge_table[i].valid)
            continue;
        if (edge_table[i].confidence > 1)
            --edge_table[i].confidence;
        else {
            edge_table[i].confidence = 0;
            edge_table[i].valid = 0;
        }
    }
}

static void ObserveDemandTransition(uint64_t line)
{
    ++demand_clock;
    if (previous_demand_valid &&
        demand_clock - previous_demand_clock <= ADJACENCY_WINDOW) {
        if (line > previous_demand_line && line - previous_demand_line == 1)
            TrainEdge(previous_demand_line, 1);
        else if (previous_demand_line > line && previous_demand_line - line == 1)
            TrainEdge(previous_demand_line, 2);
    }

    previous_demand_line = line;
    previous_demand_clock = demand_clock;
    previous_demand_valid = 1;

    if ((demand_clock % TRANSITION_DECAY_INTERVAL) == 0)
        DecayEdgeTable();
}

static uint32_t CountOtherSupportedWays(uint32_t set, uint32_t excluded_way)
{
    uint32_t count = 0;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (way == excluded_way)
            continue;
        if ((GetMeta(set, way) & 0x07) >= 2)
            ++count;
    }
    return count;
}

static void UpdateLocalPrice(uint32_t set, bool supported_hit, bool costly_miss)
{
    if (supported_hit && supported_hits[set] < 15)
        ++supported_hits[set];
    if (costly_miss && bundle_costs[set] < 15)
        ++bundle_costs[set];

    if (static_cast<uint32_t>(supported_hits[set]) + bundle_costs[set] >= LOCAL_PRICE_SAMPLE) {
        if (supported_hits[set] > bundle_costs[set]) {
            if (bundle_price[set] < 7)
                ++bundle_price[set];
        } else if (bundle_costs[set] > supported_hits[set]) {
            if (bundle_price[set] > 0)
                --bundle_price[set];
        }
        supported_hits[set] = 0;
        bundle_costs[set] = 0;
    }
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        bundle_price[set] = 3;
        tie_cursor[set] = 0;
        supported_hits[set] = 0;
        bundle_costs[set] = 0;
        writeback_credit[set] = 0;
        for (uint32_t byte = 0; byte < 8; ++byte)
            resident_meta[set][byte] = 0;
    }

    for (uint32_t i = 0; i < EDGE_TABLE_SIZE; ++i) {
        edge_table[i].key = 0;
        edge_table[i].confidence = 0;
        edge_table[i].valid = 0;
        edge_table[i].padding = 0;
    }

    demand_clock = 0;
    previous_demand_line = 0;
    previous_demand_clock = 0;
    previous_demand_valid = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;
    const uint32_t s = set & (LLC_SETS - 1);

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    uint32_t victim = tie_cursor[s] & (LLC_WAYS - 1);
    uint32_t best_score = 0xffffffffU;
    const uint32_t start = tie_cursor[s] & (LLC_WAYS - 1);

    for (uint32_t step = 0; step < LLC_WAYS; ++step) {
        const uint32_t way = (start + step) & (LLC_WAYS - 1);
        const uint8_t meta = GetMeta(s, way);
        const uint32_t support = meta & 0x07;
        uint32_t score = support * bundle_price[s];

        // Writeback-only residency receives a small, bounded allowance based
        // on recent writeback hits in this set; it cannot dominate bundle value.
        if (meta & 0x08) {
            if (writeback_credit[s] >= 5)
                score += 2;
            else if (writeback_credit[s] >= 2)
                score += 1;
        }

        if (score < best_score) {
            best_score = score;
            victim = way;
        }
    }

    tie_cursor[s] = static_cast<uint8_t>((victim + 1) & (LLC_WAYS - 1));
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;
    if (way >= LLC_WAYS)
        return;

    const uint32_t s = set & (LLC_SETS - 1);
    const uint64_t line = paddr >> 6;
    const bool demand = (type == 0 || type == 1);
    const bool writeback = (type == 3);

    if (demand) {
        const uint8_t old_meta = GetMeta(s, way);
        const bool supported_hit = hit && ((old_meta & 0x07) >= 2);
        const bool costly_miss = !hit && (CountOtherSupportedWays(s, way) != 0);
        UpdateLocalPrice(s, supported_hit, costly_miss);

        if (writeback_credit[s] > 0)
            --writeback_credit[s];

        ObserveDemandTransition(line);
        const uint8_t support = BundleSupport(line);
        SetMeta(s, way, static_cast<uint8_t>(support & 0x07));
    } else if (writeback) {
        if (hit) {
            if (writeback_credit[s] < 7)
                ++writeback_credit[s];
        } else {
            SetMeta(s, way, 0x08);
        }
    } else if (!hit) {
        // Prefetch fills carry no demand-bundle evidence.
        SetMeta(s, way, 0);
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}