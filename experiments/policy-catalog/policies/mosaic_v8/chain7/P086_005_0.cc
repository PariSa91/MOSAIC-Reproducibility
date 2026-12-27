#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define GHOST_BUCKETS 256
#define GHOST_WAYS 2
#define PREF_SATURATION 15
#define HIT_EVIDENCE_MAX 7
#define CLASS_HIT_WEIGHT 8

struct GhostRecord {
    uint64_t line_address;
    uint8_t evicted_class;
    uint8_t competitor_mask;
    uint8_t valid;
    uint8_t reserved[5];
};

static_assert(sizeof(GhostRecord) == 16, "GhostRecord must remain compact");

// Three bits per resident line: saturating demand-recurrence rank and writeback observed.
static uint64_t line_history[LLC_SETS];
static GhostRecord ghosts[GHOST_BUCKETS][GHOST_WAYS];
static uint8_t ghost_cursor[GHOST_BUCKETS];
static uint8_t tie_cursor[LLC_SETS];
// A nonzero value records the empty way selected by the immediately preceding lookup.
static uint8_t pending_empty_way[LLC_SETS];
// Positive preference[a][b] means class a has demonstrated greater demand value than b.
static int8_t preference[8][8];
static uint8_t demand_hit_evidence[8];
static uint32_t demand_event_clock;

static uint64_t mix_address(uint64_t value)
{
    value ^= value >> 30;
    value *= UINT64_C(0xbf58476d1ce4e5b9);
    value ^= value >> 27;
    value *= UINT64_C(0x94d049bb133111eb);
    value ^= value >> 31;
    return value;
}

static uint32_t get_history(uint32_t set, uint32_t way)
{
    return static_cast<uint32_t>((line_history[set] >> (way * 3)) & UINT64_C(7));
}

static void set_history(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t shift = way * 3;
    const uint64_t mask = UINT64_C(7) << shift;
    line_history[set] = (line_history[set] & ~mask) | ((static_cast<uint64_t>(value) & UINT64_C(7)) << shift);
}

static uint32_t ghost_bucket(uint64_t line_address)
{
    return static_cast<uint32_t>(mix_address(line_address)) & (GHOST_BUCKETS - 1);
}

static int find_ghost(uint64_t line_address)
{
    const uint32_t bucket = ghost_bucket(line_address);
    for (uint32_t way = 0; way < GHOST_WAYS; ++way)
        if (ghosts[bucket][way].valid && ghosts[bucket][way].line_address == line_address)
            return static_cast<int>(way);
    return -1;
}

static void clear_ghost(uint64_t line_address)
{
    const uint32_t bucket = ghost_bucket(line_address);
    const int way = find_ghost(line_address);
    if (way >= 0)
        ghosts[bucket][way].valid = 0;
}

static void update_preference(uint32_t better_class, uint32_t worse_class)
{
    if (better_class >= 8 || worse_class >= 8 || better_class == worse_class)
        return;

    int value = preference[better_class][worse_class] + 1;
    if (value > PREF_SATURATION)
        value = PREF_SATURATION;
    preference[better_class][worse_class] = static_cast<int8_t>(value);

    value = preference[worse_class][better_class] - 1;
    if (value < -PREF_SATURATION)
        value = -PREF_SATURATION;
    preference[worse_class][better_class] = static_cast<int8_t>(value);
}

static void train_from_demand_return(uint64_t line_address)
{
    const uint32_t bucket = ghost_bucket(line_address);
    const int way = find_ghost(line_address);
    if (way < 0)
        return;

    const GhostRecord record = ghosts[bucket][way];
    const uint32_t evicted_class = record.evicted_class & 7u;
    for (uint32_t other_class = 0; other_class < 8; ++other_class) {
        if ((record.competitor_mask & (1u << other_class)) != 0)
            update_preference(evicted_class, other_class);
    }
    ghosts[bucket][way].valid = 0;
}

static void remember_eviction(uint64_t line_address, uint32_t evicted_class,
                              uint8_t competitor_mask)
{
    const uint32_t bucket = ghost_bucket(line_address);
    int destination = find_ghost(line_address);

    if (destination < 0) {
        for (uint32_t way = 0; way < GHOST_WAYS; ++way) {
            if (!ghosts[bucket][way].valid) {
                destination = static_cast<int>(way);
                break;
            }
        }
    }

    if (destination < 0) {
        destination = ghost_cursor[bucket] % GHOST_WAYS;
        ghost_cursor[bucket] = static_cast<uint8_t>((destination + 1) % GHOST_WAYS);
    }

    GhostRecord &record = ghosts[bucket][destination];
    record.line_address = line_address;
    record.evicted_class = static_cast<uint8_t>(evicted_class & 3u);
    record.competitor_mask = competitor_mask;
    record.valid = 1;
}

static void record_demand_event(bool hit, uint32_t history_class)
{
    if (hit && history_class < 8 && demand_hit_evidence[history_class] < HIT_EVIDENCE_MAX)
        ++demand_hit_evidence[history_class];

    ++demand_event_clock;
    if ((demand_event_clock & 255u) == 0) {
        for (uint32_t c = 0; c < 8; ++c)
            if (demand_hit_evidence[c] != 0)
                --demand_hit_evidence[c];

        // Let return-based rankings follow changing demand behavior instead of persisting indefinitely.
        for (uint32_t a = 0; a < 8; ++a) {
            for (uint32_t b = 0; b < 8; ++b) {
                if (preference[a][b] > 0)
                    --preference[a][b];
                else if (preference[a][b] < 0)
                    ++preference[a][b];
            }
        }
    }
}

static int32_t class_value(uint32_t history_class)
{
    int32_t pairwise = 0;
    for (uint32_t other = 0; other < 8; ++other)
        pairwise += static_cast<int32_t>(preference[history_class][other]);

    // Return-based displacement regret leads; observed demand hits provide a smaller secondary signal.
    return pairwise * CLASS_HIT_WEIGHT + demand_hit_evidence[history_class];
}

void InitReplacementState()
{
    cout << "Initialize Delayed Displacement-Regret Ledger replacement state" << endl;

    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        line_history[set] = 0;
        tie_cursor[set] = 0;
        pending_empty_way[set] = 0;
    }

    for (uint32_t bucket = 0; bucket < GHOST_BUCKETS; ++bucket) {
        ghost_cursor[bucket] = 0;
        for (uint32_t way = 0; way < GHOST_WAYS; ++way) {
            ghosts[bucket][way].line_address = 0;
            ghosts[bucket][way].evicted_class = 0;
            ghosts[bucket][way].competitor_mask = 0;
            ghosts[bucket][way].valid = 0;
        }
    }

    for (uint32_t a = 0; a < 8; ++a) {
        demand_hit_evidence[a] = 0;
        for (uint32_t b = 0; b < 8; ++b)
            preference[a][b] = 0;
    }
    demand_event_clock = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    pending_empty_way[set] = 0;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid) {
            pending_empty_way[set] = static_cast<uint8_t>(way + 1);
            return way;
        }
    }

    const uint32_t start = tie_cursor[set] & (LLC_WAYS - 1);
    tie_cursor[set] = static_cast<uint8_t>((tie_cursor[set] + 1) & (LLC_WAYS - 1));

    uint32_t victim = start;
    int32_t lowest_value = class_value(get_history(set, start));
    for (uint32_t offset = 1; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        const int32_t value = class_value(get_history(set, way));
        if (value < lowest_value) {
            lowest_value = value;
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
    (void)PC;

    if (set >= LLC_SETS || way >= LLC_WAYS)
        return;

    const bool demand = (type == LOAD || type == RFO);
    const uint64_t line_address = paddr >> 6;

    if (demand) {
        train_from_demand_return(line_address);
        if (hit)
            record_demand_event(true, get_history(set, way));
        else
            record_demand_event(false, 0);
    } else if (type == WRITEBACK) {
        // A writeback return is not evidence that retaining the evicted line earned a demand hit.
        clear_ghost(line_address);
    }

    if (hit) {
        pending_empty_way[set] = 0;
        uint32_t history = get_history(set, way);
        if (type == LOAD || type == RFO) {
            uint32_t demand_rank = history & 3u;
            if (demand_rank < 3u)
                ++demand_rank;
            history = (history & 4u) | demand_rank;
        } else if (type == WRITEBACK) {
            history |= 4u;
        }
        set_history(set, way, history);
        return;
    }

    const bool was_empty = (pending_empty_way[set] == static_cast<uint8_t>(way + 1));
    pending_empty_way[set] = 0;

    if (!was_empty && demand) {
        const uint32_t evicted_class = get_history(set, way);
        uint8_t competitors = 0;
        for (uint32_t other_way = 0; other_way < LLC_WAYS; ++other_way) {
            if (other_way == way)
                continue;
            competitors |= static_cast<uint8_t>(1u << get_history(set, other_way));
        }
        remember_eviction(victim_addr >> 6, evicted_class, competitors);
    }

    uint32_t new_history = 0;
    if (type == LOAD || type == RFO)
        new_history = 1u;
    else if (type == WRITEBACK)
        new_history = 4u;
    set_history(set, way, new_history);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}