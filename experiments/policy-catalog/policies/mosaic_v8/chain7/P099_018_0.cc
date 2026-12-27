#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16
#define RETURN_BUCKETS 256
#define RETURN_WAYS 2
#define PREF_SATURATION 30
#define HIT_EVIDENCE_MAX 6
#define DECAY_INTERVAL 256
#define RETURN_SCORE_WEIGHT 4
#define DEMAND_RANK_WEIGHT 16
#define WRITEBACK_ONLY_PENALTY 10

struct ReturnRecord {
    uint64_t line_address;
    uint8_t score;
    uint8_t pending;
    uint8_t handoff_class;
    uint8_t competitor_mask;
    uint8_t valid;
};

// Four bits per way: two demand-rank bits, one writeback bit, one spare bit.
static uint64_t line_history[LLC_SETS];
static ReturnRecord return_table[RETURN_BUCKETS][RETURN_WAYS];
static uint8_t return_cursor[RETURN_BUCKETS];
static uint8_t tie_cursor[LLC_SETS];
static uint8_t pending_empty_way[LLC_SETS];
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
    return static_cast<uint32_t>((line_history[set] >> (way * 4)) & UINT64_C(15));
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

static uint32_t return_bucket(uint64_t line_address)
{
    return static_cast<uint32_t>(mix_address(line_address)) & (RETURN_BUCKETS - 1);
}

static ReturnRecord *find_record(uint64_t line_address)
{
    const uint32_t bucket = return_bucket(line_address);
    for (uint32_t way = 0; way < RETURN_WAYS; ++way) {
        ReturnRecord &record = return_table[bucket][way];
        if (record.valid && record.line_address == line_address)
            return &record;
    }
    return 0;
}

static ReturnRecord *get_record(uint64_t line_address)
{
    ReturnRecord *existing = find_record(line_address);
    if (existing != 0)
        return existing;

    const uint32_t bucket = return_bucket(line_address);
    for (uint32_t way = 0; way < RETURN_WAYS; ++way) {
        ReturnRecord &record = return_table[bucket][way];
        if (!record.valid) {
            record.line_address = line_address;
            record.score = 3;
            record.pending = 0;
            record.handoff_class = 0;
            record.competitor_mask = 0;
            record.valid = 1;
            return &record;
        }
    }

    const uint32_t replace_way = return_cursor[bucket] % RETURN_WAYS;
    return_cursor[bucket] = static_cast<uint8_t>((replace_way + 1) % RETURN_WAYS);
    ReturnRecord &record = return_table[bucket][replace_way];
    record.line_address = line_address;
    record.score = 3;
    record.pending = 0;
    record.handoff_class = 0;
    record.competitor_mask = 0;
    record.valid = 1;
    return &record;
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

static void train_competitors(uint32_t winner, uint8_t competitors)
{
    for (uint32_t other = 0; other < 8; ++other) {
        if ((competitors & static_cast<uint8_t>(1u << other)) != 0)
            update_preference(winner, other);
    }
}

static uint8_t resident_competitors(uint32_t set, uint32_t excluded_way)
{
    uint8_t competitors = 0;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (way != excluded_way)
            competitors |= static_cast<uint8_t>(1u << history_class(get_history(set, way)));
    }
    return competitors;
}

static void age_demand_evidence()
{
    ++demand_event_clock;
    if ((demand_event_clock % DECAY_INTERVAL) != 0)
        return;

    for (uint32_t cls = 0; cls < 8; ++cls) {
        if (demand_hit_evidence[cls] != 0)
            --demand_hit_evidence[cls];
        for (uint32_t other = 0; other < 8; ++other) {
            if (preference[cls][other] > 0)
                --preference[cls][other];
            else if (preference[cls][other] < 0)
                ++preference[cls][other];
        }
    }
}

static void resolve_failed_handoff(uint64_t line_address)
{
    ReturnRecord *record = find_record(line_address);
    if (record != 0 && record->pending) {
        if (record->score > 0)
            --record->score;
        record->pending = 0;
    }
}

static void observe_writeback(uint32_t set, uint32_t way, uint64_t line_address)
{
    ReturnRecord *record = get_record(line_address);
    if (record->pending && record->score > 0)
        --record->score;

    record->pending = 1;
    record->handoff_class = static_cast<uint8_t>(history_class(get_history(set, way)));
    record->competitor_mask = resident_competitors(set, way);
}

static int32_t class_value(uint32_t history)
{
    const uint32_t cls = history_class(history);
    int32_t pairwise = 0;
    for (uint32_t other = 0; other < 8; ++other)
        pairwise += static_cast<int32_t>(preference[cls][other]);

    int32_t value = pairwise * (HIT_EVIDENCE_MAX + 1);
    value += static_cast<int32_t>(demand_hit_evidence[cls]);
    value += static_cast<int32_t>(history & 3u) * DEMAND_RANK_WEIGHT;
    if ((history & 4u) != 0 && (history & 3u) == 0)
        value -= WRITEBACK_ONLY_PENALTY;
    return value;
}

static int32_t return_value(uint64_t line_address)
{
    ReturnRecord *record = find_record(line_address);
    if (record == 0)
        return 0;
    return (static_cast<int32_t>(record->score) - 3) * RETURN_SCORE_WEIGHT;
}

void InitReplacementState()
{
    cout << "Initialize Handoff-Conditioned Competition Ledger replacement state" << endl;

    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        line_history[set] = 0;
        tie_cursor[set] = 0;
        pending_empty_way[set] = 0;
    }

    for (uint32_t bucket = 0; bucket < RETURN_BUCKETS; ++bucket) {
        return_cursor[bucket] = 0;
        for (uint32_t way = 0; way < RETURN_WAYS; ++way) {
            return_table[bucket][way].line_address = 0;
            return_table[bucket][way].score = 3;
            return_table[bucket][way].pending = 0;
            return_table[bucket][way].handoff_class = 0;
            return_table[bucket][way].competitor_mask = 0;
            return_table[bucket][way].valid = 0;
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
    const uint64_t first_line = current_set[start].full_addr >> 6;
    int32_t lowest = class_value(get_history(set, start)) + return_value(first_line);
    for (uint32_t offset = 1; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        const uint64_t line_address = current_set[way].full_addr >> 6;
        const int32_t value = class_value(get_history(set, way)) + return_value(line_address);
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
    (void)PC;

    if (set >= LLC_SETS)
        return;
    if (way == 16)
        return;
    if (way >= LLC_WAYS)
        return;

    const bool demand = (type == LOAD || type == RFO);
    const uint64_t line_address = paddr >> 6;

    if (demand) {
        age_demand_evidence();

        ReturnRecord *record = find_record(line_address);
        if (record != 0 && record->pending) {
            train_competitors(record->handoff_class, record->competitor_mask);
            if (record->score < 7)
                ++record->score;
            record->pending = 0;
        }

        if (hit) {
            const uint32_t old_history = get_history(set, way);
            const uint32_t hit_class = history_class(old_history);
            if (demand_hit_evidence[hit_class] < HIT_EVIDENCE_MAX)
                ++demand_hit_evidence[hit_class];
            train_competitors(hit_class, resident_competitors(set, way));
        }
    }

    const bool was_empty = (pending_empty_way[set] == static_cast<uint8_t>(way + 1));
    pending_empty_way[set] = 0;

    if (!hit && !was_empty)
        resolve_failed_handoff(victim_addr >> 6);

    if (hit) {
        uint32_t history = get_history(set, way);
        if (demand) {
            uint32_t rank = history & 3u;
            if (rank < 3u)
                ++rank;
            history = (history & 4u) | rank;
        } else if (type == WRITEBACK) {
            history |= 4u;
        }
        set_history(set, way, history);

        if (type == WRITEBACK)
            observe_writeback(set, way, line_address);
        return;
    }

    uint32_t new_history = 0;
    if (demand)
        new_history = 1u;
    else if (type == WRITEBACK)
        new_history = 4u;
    set_history(set, way, new_history);

    if (type == WRITEBACK)
        observe_writeback(set, way, line_address);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}