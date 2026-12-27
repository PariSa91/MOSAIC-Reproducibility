#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define PREF_SATURATION 30
#define HIT_EVIDENCE_MAX 6
#define DECAY_INTERVAL 256
#define PENDING_WINDOW 64
#define CONVERSION_WEIGHT 24
#define PENDING_PENALTY 12
#define DEMAND_RANK_WEIGHT 16
#define WRITEBACK_ONLY_PENALTY 10

#define TOTAL_LINES (LLC_SETS * LLC_WAYS)

// One byte per resident line: demand rank (2 bits), ever-WB (1 bit),
// pending-WB conversion window (1 bit), and conversion credit (3 bits).
static uint8_t line_state[LLC_SETS][LLC_WAYS];
static uint8_t tie_cursor[LLC_SETS];
static uint8_t demand_hit_evidence[8];
static int8_t preference[8][8];
static uint32_t demand_event_clock;
static uint32_t pending_sweep_cursor;

static uint32_t state_class(uint8_t state)
{
    return (state & 3u) | ((state & 4u) ? 4u : 0u);
}

static void update_preference(uint32_t winner, uint32_t other)
{
    if (winner >= 8 || other >= 8 || winner == other)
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

static void advance_demand_event()
{
    ++demand_event_clock;

    // Incrementally expire pending writeback marks. Each resident line is
    // examined once per PENDING_WINDOW demand events, without storing timestamps.
    const uint32_t chunk = TOTAL_LINES / PENDING_WINDOW;
    for (uint32_t i = 0; i < chunk; ++i) {
        const uint32_t index = pending_sweep_cursor;
        const uint32_t set = index / LLC_WAYS;
        const uint32_t way = index % LLC_WAYS;
        line_state[set][way] &= static_cast<uint8_t>(~8u);
        ++pending_sweep_cursor;
        if (pending_sweep_cursor == TOTAL_LINES)
            pending_sweep_cursor = 0;
    }

    if ((demand_event_clock % DECAY_INTERVAL) != 0)
        return;

    for (uint32_t c = 0; c < 8; ++c) {
        if (demand_hit_evidence[c] != 0)
            --demand_hit_evidence[c];
        for (uint32_t d = 0; d < 8; ++d) {
            if (preference[c][d] > 0)
                --preference[c][d];
            else if (preference[c][d] < 0)
                ++preference[c][d];
        }
    }
}

static void train_demand_hit(uint32_t set, uint32_t way, uint32_t hit_class)
{
    if (hit_class < 8 && demand_hit_evidence[hit_class] < HIT_EVIDENCE_MAX)
        ++demand_hit_evidence[hit_class];

    // A hit casts one comparison vote per competing class, independent of
    // how many resident ways happen to belong to that class.
    uint8_t competitors = 0;
    for (uint32_t other_way = 0; other_way < LLC_WAYS; ++other_way) {
        if (other_way == way)
            continue;
        const uint32_t other_class = state_class(line_state[set][other_way]);
        competitors |= static_cast<uint8_t>(1u << other_class);
    }

    for (uint32_t other_class = 0; other_class < 8; ++other_class)
        if ((competitors & (1u << other_class)) != 0)
            update_preference(hit_class, other_class);
}

static int32_t victim_value(uint8_t state)
{
    const uint32_t cls = state_class(state);
    int32_t pairwise = 0;
    for (uint32_t other = 0; other < 8; ++other)
        pairwise += static_cast<int32_t>(preference[cls][other]);

    const uint32_t rank = state & 3u;
    const uint32_t conversion = (state >> 4) & 7u;
    int32_t value = pairwise * (HIT_EVIDENCE_MAX + 1);
    value += static_cast<int32_t>(demand_hit_evidence[cls]);
    value += static_cast<int32_t>(rank) * DEMAND_RANK_WEIGHT;
    value += static_cast<int32_t>(conversion) * CONVERSION_WEIGHT;

    // A writeback-only line without demand recurrence is a weaker candidate
    // than a line that has demonstrated demand value.
    if ((state & 4u) != 0 && rank == 0)
        value -= WRITEBACK_ONLY_PENALTY;
    if ((state & 8u) != 0)
        value -= PENDING_PENALTY;

    return value;
}

void InitReplacementState()
{
    cout << "Initialize Resident Writeback-Conversion Demand Tournament" << endl;

    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        tie_cursor[set] = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            line_state[set][way] = 0;
    }

    for (uint32_t a = 0; a < 8; ++a) {
        demand_hit_evidence[a] = 0;
        for (uint32_t b = 0; b < 8; ++b)
            preference[a][b] = 0;
    }
    demand_event_clock = 0;
    pending_sweep_cursor = 0;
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

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const uint32_t start = tie_cursor[set] & (LLC_WAYS - 1);
    tie_cursor[set] = static_cast<uint8_t>((tie_cursor[set] + 1) & (LLC_WAYS - 1));

    uint32_t victim = start;
    int32_t lowest = victim_value(line_state[set][start]);
    for (uint32_t offset = 1; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        const int32_t value = victim_value(line_state[set][way]);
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
        advance_demand_event();

    uint8_t state = line_state[set][way];

    if (hit) {
        if (demand) {
            const uint32_t old_class = state_class(state);
            train_demand_hit(set, way, old_class);

            uint32_t rank = state & 3u;
            if (rank < 3u)
                ++rank;
            state = static_cast<uint8_t>((state & ~3u) | rank);

            // Successful demand conversion after a recent writeback earns
            // persistent resident credit; the transient mark is consumed.
            if ((state & 8u) != 0) {
                uint32_t conversion = (state >> 4) & 7u;
                if (conversion < 7u)
                    ++conversion;
                state = static_cast<uint8_t>((state & ~0x78u) |
                                             (conversion << 4));
            }
        } else if (type == WRITEBACK) {
            state |= 12u; // ever-WB and a fresh pending conversion mark
        }
        line_state[set][way] = state;
        return;
    }

    // A fill replaces the way's old resident metadata. A WRITEBACK fill is
    // marked as recent-WB but receives no demand-rank or conversion credit.
    if (demand) {
        line_state[set][way] = 1u;
    } else if (type == WRITEBACK) {
        line_state[set][way] = 12u;
    } else {
        line_state[set][way] = 0u;
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}