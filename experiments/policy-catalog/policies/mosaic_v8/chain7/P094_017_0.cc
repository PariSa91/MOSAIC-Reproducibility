#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define DEMAND_RANK_WEIGHT 16
#define WRITEBACK_ONLY_PENALTY 10
#define PREF_SATURATION 30
#define HIT_EVIDENCE_MAX 6
#define DECAY_INTERVAL 256

// Four bits per way: two-bit demand-recurrence rank and one writeback bit,
// with one spare bit. Total resident history is 16 KiB.
static uint64_t line_history[LLC_SETS];
static uint8_t tie_cursor[LLC_SETS];
static uint8_t pending_empty_way[LLC_SETS];

// Pairwise evidence is local to a hashed cohort of cache sets, limiting
// cross-set interference while retaining occupancy-conditioned comparisons.
#define PAIR_GROUPS 64
static int8_t preference[PAIR_GROUPS][8][8];
static uint8_t demand_hit_evidence[PAIR_GROUPS][8];
static uint32_t cohort_event_clock[PAIR_GROUPS];

static uint32_t pair_group(uint32_t set)
{
    return (set ^ (set >> 6)) & (PAIR_GROUPS - 1);
}

static uint32_t get_history(uint32_t set, uint32_t way)
{
    const uint32_t shift = way * 4;
    return static_cast<uint32_t>((line_history[set] >> shift) & UINT64_C(15));
}

static void set_history(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t shift = way * 4;
    const uint64_t mask = UINT64_C(15) << shift;
    line_history[set] = (line_history[set] & ~mask) |
        ((static_cast<uint64_t>(value) & UINT64_C(15)) << shift);
}

static uint32_t history_class(uint32_t history)
{
    return (history & 3u) | ((history & 4u) ? 4u : 0u);
}

static void update_preference(uint32_t group, uint32_t winner, uint32_t other)
{
    if (group >= PAIR_GROUPS || winner >= 8 || other >= 8 || winner == other)
        return;

    int value = static_cast<int>(preference[group][winner][other]) + 1;
    if (value > PREF_SATURATION)
        value = PREF_SATURATION;
    preference[group][winner][other] = static_cast<int8_t>(value);

    value = static_cast<int>(preference[group][other][winner]) - 1;
    if (value < -PREF_SATURATION)
        value = -PREF_SATURATION;
    preference[group][other][winner] = static_cast<int8_t>(value);
}

static void advance_demand_epoch(uint32_t set)
{
    const uint32_t group = pair_group(set);
    if (group >= PAIR_GROUPS)
        return;

    ++cohort_event_clock[group];
    if ((cohort_event_clock[group] % DECAY_INTERVAL) != 0)
        return;

    for (uint32_t c = 0; c < 8; ++c) {
        if (demand_hit_evidence[group][c] != 0)
            --demand_hit_evidence[group][c];
        for (uint32_t d = 0; d < 8; ++d) {
            if (preference[group][c][d] > 0)
                --preference[group][c][d];
            else if (preference[group][c][d] < 0)
                ++preference[group][c][d];
        }
    }
}

static void record_demand_hit(uint32_t set, uint32_t way, uint32_t hit_class)
{
    const uint32_t group = pair_group(set);
    if (group >= PAIR_GROUPS)
        return;

    if (hit_class < 8 && demand_hit_evidence[group][hit_class] < HIT_EVIDENCE_MAX)
        ++demand_hit_evidence[group][hit_class];

    // Count each competing class once per successful demand, avoiding
    // occupancy-driven multiplication of the same class comparison.
    uint8_t competitor_classes = 0;
    for (uint32_t other_way = 0; other_way < LLC_WAYS; ++other_way) {
        if (other_way == way)
            continue;
        const uint32_t other_class = history_class(get_history(set, other_way));
        competitor_classes |= static_cast<uint8_t>(1u << other_class);
    }
    for (uint32_t other_class = 0; other_class < 8; ++other_class) {
        if ((competitor_classes & (1u << other_class)) != 0)
            update_preference(group, hit_class, other_class);
    }
}

static int32_t victim_value(uint32_t set, uint32_t history)
{
    const uint32_t group = pair_group(set);
    const uint32_t cls = history_class(history);
    int32_t pairwise = 0;
    for (uint32_t other = 0; other < 8; ++other)
        pairwise += static_cast<int32_t>(preference[group][cls][other]);

    const uint32_t rank = history & 3u;
    int32_t value = pairwise * (HIT_EVIDENCE_MAX + 1);
    value += static_cast<int32_t>(demand_hit_evidence[group][cls]);
    value += static_cast<int32_t>(rank) * DEMAND_RANK_WEIGHT;

    // A line seen only as a writeback has no recorded demand recurrence.
    // Keep that observation distinct, but make it a modest disadvantage.
    if ((history & 4u) != 0 && rank == 0)
        value -= WRITEBACK_ONLY_PENALTY;

    return value;
}

void InitReplacementState()
{
    cout << "Initialize Occupancy-Conditioned Demand Tournament replacement state" << endl;

    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        line_history[set] = 0;
        tie_cursor[set] = 0;
        pending_empty_way[set] = 0;
    }

    for (uint32_t group = 0; group < PAIR_GROUPS; ++group) {
        cohort_event_clock[group] = 0;
        for (uint32_t a = 0; a < 8; ++a) {
            demand_hit_evidence[group][a] = 0;
            for (uint32_t b = 0; b < 8; ++b)
                preference[group][a][b] = 0;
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

    if (set >= LLC_SETS)
        return 0;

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
    int32_t lowest = victim_value(set, get_history(set, start));
    for (uint32_t offset = 1; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        const int32_t value = victim_value(set, get_history(set, way));
        if (value < lowest) {
            lowest = value;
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
    (void)paddr;
    (void)PC;
    (void)victim_addr;

    if (set >= LLC_SETS || way >= LLC_WAYS)
        return;

    const bool demand = (type == LOAD || type == RFO);
    if (demand)
        advance_demand_epoch(set);

    if (hit) {
        pending_empty_way[set] = 0;
        uint32_t history = get_history(set, way);

        if (demand) {
            record_demand_hit(set, way, history_class(history));
            uint32_t rank = history & 3u;
            if (rank < 3u)
                ++rank;
            history = (history & 4u) | rank;
        } else if (type == WRITEBACK) {
            history |= 4u;
        }
        set_history(set, way, history);
        return;
    }

    const bool was_empty = (pending_empty_way[set] == static_cast<uint8_t>(way + 1));
    pending_empty_way[set] = 0;

    uint32_t new_history = 0;
    if (demand)
        new_history = 1u;
    else if (type == WRITEBACK)
        new_history = 4u;
    set_history(set, way, new_history);

    // Fills do not count as a successful demand contest; only subsequent
    // demand hits provide class-level evidence. A selected empty way is not
    // treated as having displaced a resident line.
    (void)was_empty;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}