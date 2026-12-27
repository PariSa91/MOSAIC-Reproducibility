#include "../inc/champsim_crc2.h"

#include <stdint.h>

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16

#define WINDOW_SIZE 16
#define WINDOW_SAMPLE 8
#define NODE_BUCKETS 128
#define NODE_WAYS 4
#define PAIR_BUCKETS 256
#define PAIR_WAYS 4
#define COUNTER_MAX 31
#define DECAY_INTERVAL 256
#define DIRECT_WEIGHT 3
#define COACCESS_EDGE_WEIGHT 2

struct NodeEntry {
    uint32_t fingerprint;
    uint8_t count;
    uint8_t reserved[3];
};

struct PairEntry {
    uint32_t first;
    uint32_t second;
    uint8_t count;
    uint8_t reserved[3];
};

static NodeEntry node_table[NODE_BUCKETS][NODE_WAYS];
static PairEntry pair_table[PAIR_BUCKETS][PAIR_WAYS];
static uint32_t demand_window[WINDOW_SIZE];
static uint32_t window_count;
static uint32_t window_next;
static uint32_t demand_event_clock;
static uint8_t tie_cursor[LLC_SETS];

static uint32_t fingerprint(uint64_t line_address)
{
    uint64_t x = line_address;
    x ^= x >> 30;
    x *= UINT64_C(0xbf58476d1ce4e5b9);
    x ^= x >> 27;
    x *= UINT64_C(0x94d049bb133111eb);
    x ^= x >> 31;
    return static_cast<uint32_t>((x ^ (x >> 24) ^ (x >> 48)) & UINT64_C(0x00ffffff));
}

static uint32_t node_bucket(uint32_t fp)
{
    uint32_t x = fp * UINT32_C(0x9e3779b1);
    x ^= x >> 16;
    return x & (NODE_BUCKETS - 1);
}

static uint32_t pair_bucket(uint32_t a, uint32_t b)
{
    if (a > b) {
        const uint32_t tmp = a;
        a = b;
        b = tmp;
    }
    uint32_t x = a * UINT32_C(0x9e3779b1);
    x ^= b * UINT32_C(0x85ebca6b);
    x ^= x >> 13;
    return x & (PAIR_BUCKETS - 1);
}

static uint8_t get_node_count(uint32_t fp)
{
    const uint32_t bucket = node_bucket(fp);
    for (uint32_t way = 0; way < NODE_WAYS; ++way) {
        const NodeEntry &entry = node_table[bucket][way];
        if (entry.count != 0 && entry.fingerprint == fp)
            return entry.count;
    }
    return 0;
}

static void train_node(uint32_t fp)
{
    const uint32_t bucket = node_bucket(fp);
    int destination = -1;
    uint8_t weakest = UINT8_MAX;

    for (uint32_t way = 0; way < NODE_WAYS; ++way) {
        NodeEntry &entry = node_table[bucket][way];
        if (entry.count != 0 && entry.fingerprint == fp) {
            if (entry.count < COUNTER_MAX)
                ++entry.count;
            return;
        }
        if (entry.count == 0) {
            destination = static_cast<int>(way);
            break;
        }
        if (entry.count < weakest) {
            weakest = entry.count;
            destination = static_cast<int>(way);
        }
    }

    NodeEntry &entry = node_table[bucket][destination];
    entry.fingerprint = fp;
    entry.count = 1;
}

static uint8_t get_pair_count(uint32_t a, uint32_t b)
{
    if (a == b)
        return 0;
    if (a > b) {
        const uint32_t tmp = a;
        a = b;
        b = tmp;
    }

    const uint32_t bucket = pair_bucket(a, b);
    for (uint32_t way = 0; way < PAIR_WAYS; ++way) {
        const PairEntry &entry = pair_table[bucket][way];
        if (entry.count != 0 && entry.first == a && entry.second == b)
            return entry.count;
    }
    return 0;
}

static void train_pair(uint32_t a, uint32_t b)
{
    if (a == b)
        return;
    if (a > b) {
        const uint32_t tmp = a;
        a = b;
        b = tmp;
    }

    const uint32_t bucket = pair_bucket(a, b);
    int destination = -1;
    uint8_t weakest = UINT8_MAX;

    for (uint32_t way = 0; way < PAIR_WAYS; ++way) {
        PairEntry &entry = pair_table[bucket][way];
        if (entry.count != 0 && entry.first == a && entry.second == b) {
            if (entry.count < COUNTER_MAX)
                ++entry.count;
            return;
        }
        if (entry.count == 0) {
            destination = static_cast<int>(way);
            break;
        }
        if (entry.count < weakest) {
            weakest = entry.count;
            destination = static_cast<int>(way);
        }
    }

    PairEntry &entry = pair_table[bucket][destination];
    entry.first = a;
    entry.second = b;
    entry.count = 1;
}

static void age_tables()
{
    for (uint32_t bucket = 0; bucket < NODE_BUCKETS; ++bucket) {
        for (uint32_t way = 0; way < NODE_WAYS; ++way) {
            NodeEntry &entry = node_table[bucket][way];
            if (entry.count != 0)
                --entry.count;
        }
    }
    for (uint32_t bucket = 0; bucket < PAIR_BUCKETS; ++bucket) {
        for (uint32_t way = 0; way < PAIR_WAYS; ++way) {
            PairEntry &entry = pair_table[bucket][way];
            if (entry.count != 0)
                --entry.count;
        }
    }
}

static void train_demand_fingerprint(uint32_t fp)
{
    const uint32_t samples = (window_count < WINDOW_SAMPLE) ? window_count : WINDOW_SAMPLE;
    for (uint32_t age = 1; age <= samples; ++age) {
        const uint32_t index = (window_next + WINDOW_SIZE - age) % WINDOW_SIZE;
        train_pair(fp, demand_window[index]);
    }

    train_node(fp);
    demand_window[window_next] = fp;
    window_next = (window_next + 1) % WINDOW_SIZE;
    if (window_count < WINDOW_SIZE)
        ++window_count;

    ++demand_event_clock;
    if ((demand_event_clock % DECAY_INTERVAL) == 0)
        age_tables();
}

static uint32_t coverage_score(uint32_t fp, const uint32_t resident_fp[LLC_WAYS])
{
    uint32_t score = static_cast<uint32_t>(get_node_count(fp)) * DIRECT_WEIGHT;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (resident_fp[way] != fp)
            score += static_cast<uint32_t>(get_pair_count(fp, resident_fp[way])) * COACCESS_EDGE_WEIGHT;
    }
    return score;
}

void InitReplacementState()
{
    cout << "Initialize Demand Co-Access Coverage Graph replacement state" << endl;

    for (uint32_t bucket = 0; bucket < NODE_BUCKETS; ++bucket) {
        for (uint32_t way = 0; way < NODE_WAYS; ++way) {
            node_table[bucket][way].fingerprint = 0;
            node_table[bucket][way].count = 0;
        }
    }
    for (uint32_t bucket = 0; bucket < PAIR_BUCKETS; ++bucket) {
        for (uint32_t way = 0; way < PAIR_WAYS; ++way) {
            pair_table[bucket][way].first = 0;
            pair_table[bucket][way].second = 0;
            pair_table[bucket][way].count = 0;
        }
    }
    for (uint32_t i = 0; i < WINDOW_SIZE; ++i)
        demand_window[i] = 0;
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        tie_cursor[set] = 0;

    window_count = 0;
    window_next = 0;
    demand_event_clock = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    if (set >= LLC_SETS)
        return 0;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    uint32_t resident_fp[LLC_WAYS];
    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        resident_fp[way] = fingerprint(current_set[way].address);

    const uint32_t start = tie_cursor[set] & (LLC_WAYS - 1);
    tie_cursor[set] = static_cast<uint8_t>((tie_cursor[set] + 1) & (LLC_WAYS - 1));

    uint32_t victim = start;
    uint32_t lowest = coverage_score(resident_fp[start], resident_fp);
    for (uint32_t offset = 1; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        const uint32_t score = coverage_score(resident_fp[way], resident_fp);
        if (score < lowest) {
            lowest = score;
            victim = way;
        }
    }
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)set;
    (void)way;
    (void)PC;
    (void)victim_addr;
    (void)hit;

    if (type != LOAD && type != RFO)
        return;

    const uint32_t fp = fingerprint(paddr >> 6);
    train_demand_fingerprint(fp);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}