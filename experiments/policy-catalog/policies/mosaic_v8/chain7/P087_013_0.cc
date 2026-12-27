#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define DEMAND_RANK_WEIGHT 16
#define WRITEBACK_ONLY_PENALTY 10
#define PREF_SATURATION 30
#define HIT_EVIDENCE_MAX 6
#define DECAY_INTERVAL 256
#define POST_WB_CONVERSION_BONUS 24

// Four bits per way: two-bit demand-recurrence rank and one writeback bit,
// with one spare bit. Total resident history is 16 KiB.
static uint64_t line_history[LLC_SETS];
static uint8_t tie_cursor[LLC_SETS];
static uint8_t pending_empty_way[LLC_SETS];

// A positive preference[a][b] means class a has won more observed demand
// contests than class b. Class = demand rank (0..3) plus WB-observed bit.
static int8_t preference[16][16];
static uint8_t demand_hit_evidence[16];
static uint32_t demand_event_clock;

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
    // Bits 0-1: demand rank; bit 2: writeback observed;
    // bit 3: a demand hit occurred after the most recent writeback hit.
    return history & 15u;
}

static void update_preference(uint32_t winner, uint32_t other)
{
    if (winner >= 16 || other >= 16 || winner == other)
        return;

    int value = static_cast<int>(preference[winner][other]) + 1;
    if (value > PREF_SATURATION)
        value = PREF_SATURATION;
    preference[winner][other] = static_cast<int8_t>(value);

    value = static_cast<int>(preference[other][winner]) - 1;
    if (value < -PREF_SATURATION)
        value = -PREF_SATURATION;
    preference[other][winner] = static_cast<int8_t>(value);
}

static void advance_demand_epoch()
{
    ++demand_event_clock;
    if ((demand_event_clock % DECAY_INTERVAL) != 0)
        return;

    for (uint32_t c = 0; c < 16; ++c) {
        if (demand_hit_evidence[c] != 0)
            --demand_hit_evidence[c];
        for (uint32_t d = 0; d < 16; ++d) {
            if (preference[c][d] > 0)
                --preference[c][d];
            else if (preference[c][d] < 0)
                ++preference[c][d];
        }
    }
}

static void record_demand_hit(uint32_t set, uint32_t way, uint32_t hit_class)
{
    if (hit_class < 16 && demand_hit_evidence[hit_class] < HIT_EVIDENCE_MAX)
        ++demand_hit_evidence[hit_class];

    // Count each competing class once per successful demand, avoiding
    // occupancy-driven multiplication of the same class comparison.
    uint16_t competitor_classes = 0;
    for (uint32_t other_way = 0; other_way < LLC_WAYS; ++other_way) {
        if (other_way == way)
            continue;
        const uint32_t other_class = history_class(get_history(set, other_way));
        competitor_classes |= static_cast<uint16_t>(1u << other_class);
    }
    for (uint32_t other_class = 0; other_class < 16; ++other_class) {
        if ((competitor_classes & (1u << other_class)) != 0)
            update_preference(hit_class, other_class);
    }
}

static int32_t victim_value(uint32_t history)
{
    const uint32_t cls = history_class(history);
    int32_t pairwise = 0;
    for (uint32_t other = 0; other < 16; ++other)
        pairwise += static_cast<int32_t>(preference[cls][other]);

    const uint32_t rank = history & 3u;
    int32_t value = pairwise * (HIT_EVIDENCE_MAX + 1);
    value += static_cast<int32_t>(demand_hit_evidence[cls]);
    value += static_cast<int32_t>(rank) * DEMAND_RANK_WEIGHT;

    // A demand hit after the latest writeback is direct evidence of
    // long-term demand value, regardless of what caused that writeback.
    if ((history & 8u) != 0)
        value += POST_WB_CONVERSION_BONUS;

    // A writeback-only line without a later demand return has no recorded
    // demand recurrence and remains a modestly weaker resident.
    if ((history & 4u) != 0 && (history & 8u) == 0 && rank == 0)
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

    for (uint32_t a = 0; a < 16; ++a) {
        demand_hit_evidence[a] = 0;
        for (uint32_t b = 0; b < 16; ++b)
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
    int32_t lowest = victim_value(get_history(set, start));
    for (uint32_t offset = 1; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        const int32_t value = victim_value(get_history(set, way));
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
        advance_demand_epoch();

    if (hit) {
        pending_empty_way[set] = 0;
        uint32_t history = get_history(set, way);

        if (demand) {
            // A demand hit after a writeback marks the line as converted to
            // demonstrated demand value; then credit that resulting class.
            if ((history & 4u) != 0)
                history |= 8u;
            uint32_t rank = history & 3u;
            if (rank < 3u)
                ++rank;
            history = (history & 12u) | rank;
            record_demand_hit(set, way, history_class(history));
        } else if (type == WRITEBACK) {
            // A new writeback starts a fresh post-writeback observation window.
            history = (history | 4u) & ~8u;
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