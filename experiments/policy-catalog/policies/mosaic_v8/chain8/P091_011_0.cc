#include "../inc/champsim_crc2.h"

#define CONTEXT_WEIGHT 2
#define RETURN_WINDOW 128

static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;
static const uint32_t CLASS_COUNT = 16;
static const uint32_t CONTEXT_COUNT = 8;
static const uint32_t LEDGER_ENTRIES = 32;

// Four-bit classes are packed two ways per byte.
static uint8_t resident_classes[LLC_SETS][8];
static uint16_t resident_valid[LLC_SETS];
static uint8_t tie_cursor[LLC_SETS];

// Global return-regret comparisons and context-conditioned comparisons.
static int8_t global_preference[CLASS_COUNT][CLASS_COUNT];
static int8_t context_preference[CONTEXT_COUNT][CLASS_COUNT][CLASS_COUNT];

struct EvictionRecord {
    uint16_t set;
    uint16_t stamp;
    uint16_t reused_classes;
    uint8_t cls;
    uint8_t context;
    uint8_t valid;
    uint8_t survivors[LLC_WAYS];
};

static EvictionRecord ledger[LEDGER_ENTRIES];
static uint8_t ledger_cursor;
static uint16_t demand_clock;
static uint16_t recent_demand_sets[4];
static uint8_t recent_set_count;

static uint8_t LineClass(uint64_t line_address)
{
    uint64_t x = line_address;
    x ^= x >> 17;
    x *= 0x9e3779b97f4a7c15ULL;
    x ^= x >> 29;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 32;
    return static_cast<uint8_t>(x & (CLASS_COUNT - 1));
}

static uint8_t GetResidentClass(uint32_t set, uint32_t way)
{
    const uint8_t packed = resident_classes[set][way >> 1];
    return static_cast<uint8_t>((way & 1) ? (packed >> 4) : (packed & 0x0f));
}

static void SetResidentClass(uint32_t set, uint32_t way, uint8_t cls)
{
    uint8_t& packed = resident_classes[set][way >> 1];
    cls &= 0x0f;
    if (way & 1)
        packed = static_cast<uint8_t>((packed & 0x0f) | (cls << 4));
    else
        packed = static_cast<uint8_t>((packed & 0xf0) | cls);
}

static uint8_t CurrentContext()
{
    uint32_t h = 0x9e3779b9U;
    for (uint32_t i = 0; i < recent_set_count; ++i) {
        h ^= static_cast<uint32_t>(recent_demand_sets[i]) + 0x9e3779b9U + (h << 6) + (h >> 2);
        h ^= h >> 16;
        h *= 0x7feb352dU;
        h ^= h >> 15;
    }
    return static_cast<uint8_t>(h & (CONTEXT_COUNT - 1));
}

static void AddDemandSet(uint32_t set)
{
    uint32_t found = recent_set_count;
    for (uint32_t i = 0; i < recent_set_count; ++i) {
        if (recent_demand_sets[i] == set) {
            found = i;
            break;
        }
    }
    if (found < recent_set_count) {
        for (uint32_t i = found; i + 1 < recent_set_count; ++i)
            recent_demand_sets[i] = recent_demand_sets[i + 1];
        --recent_set_count;
    }
    if (recent_set_count == 4) {
        for (uint32_t i = 0; i < 3; ++i)
            recent_demand_sets[i] = recent_demand_sets[i + 1];
        recent_set_count = 3;
    }
    recent_demand_sets[recent_set_count++] = static_cast<uint16_t>(set);
}

static void TrainComparison(uint8_t returning, uint8_t survivor, uint8_t context)
{
    if (returning == survivor)
        return;

    int a = global_preference[returning][survivor];
    int b = global_preference[survivor][returning];
    if (a < 7)
        global_preference[returning][survivor] = static_cast<int8_t>(a + 1);
    if (b > -7)
        global_preference[survivor][returning] = static_cast<int8_t>(b - 1);

    a = context_preference[context][returning][survivor];
    b = context_preference[context][survivor][returning];
    if (a < 5)
        context_preference[context][returning][survivor] = static_cast<int8_t>(a + 1);
    if (b > -5)
        context_preference[context][survivor][returning] = static_cast<int8_t>(b - 1);
}

static bool RecordIsRecent(const EvictionRecord& record)
{
    const uint16_t age = static_cast<uint16_t>(demand_clock - record.stamp);
    return record.valid && age <= RETURN_WINDOW;
}

static void RecordEviction(uint32_t set, uint32_t victim, const BLOCK* current_set)
{
    EvictionRecord& record = ledger[ledger_cursor];
    ledger_cursor = static_cast<uint8_t>((ledger_cursor + 1) & (LEDGER_ENTRIES - 1));

    record.set = static_cast<uint16_t>(set);
    record.stamp = demand_clock;
    record.reused_classes = 0;
    record.cls = LineClass(current_set[victim].address);
    record.context = CurrentContext();
    record.valid = 1;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        record.survivors[way] = (way == victim || !current_set[way].valid)
            ? 0xff
            : LineClass(current_set[way].address);
    }
}

static void MarkSurvivorDemandReuse(uint32_t set, uint8_t cls)
{
    const uint16_t class_bit = static_cast<uint16_t>(1U << cls);
    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i) {
        EvictionRecord& record = ledger[i];
        if (!RecordIsRecent(record) || record.set != set)
            continue;
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (record.survivors[way] == cls) {
                record.reused_classes |= class_bit;
                break;
            }
        }
    }
}

static void ObserveDemandReturn(uint32_t set, uint32_t incoming_way, uint8_t cls)
{
    uint32_t selected = LEDGER_ENTRIES;
    uint16_t selected_age = 0xffff;
    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i) {
        const EvictionRecord& record = ledger[i];
        if (RecordIsRecent(record) && record.set == set && record.cls == cls) {
            const uint16_t age = static_cast<uint16_t>(demand_clock - record.stamp);
            if (age < selected_age) {
                selected = i;
                selected_age = age;
            }
        }
    }
    if (selected == LEDGER_ENTRIES)
        return;

    bool resident_class[CLASS_COUNT] = { false };
    const uint16_t valid = resident_valid[set];
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (way != incoming_way && (valid & (static_cast<uint16_t>(1U) << way)))
            resident_class[GetResidentClass(set, way)] = true;
    }

    bool trained[CLASS_COUNT] = { false };
    EvictionRecord& record = ledger[selected];
    for (uint32_t i = 0; i < LLC_WAYS; ++i) {
        const uint8_t alternative = record.survivors[i];
        const bool reused_after_eviction = alternative < CLASS_COUNT &&
            (record.reused_classes & static_cast<uint16_t>(1U << alternative));
        if (reused_after_eviction && resident_class[alternative] && !trained[alternative]) {
            TrainComparison(cls, alternative, record.context);
            trained[alternative] = true;
        }
    }
    record.valid = 0;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        resident_valid[set] = 0;
        tie_cursor[set] = 0;
        for (uint32_t byte = 0; byte < 8; ++byte)
            resident_classes[set][byte] = 0;
    }
    for (uint32_t a = 0; a < CLASS_COUNT; ++a) {
        for (uint32_t b = 0; b < CLASS_COUNT; ++b) {
            global_preference[a][b] = 0;
            for (uint32_t c = 0; c < CONTEXT_COUNT; ++c)
                context_preference[c][a][b] = 0;
        }
    }
    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i) {
        ledger[i].set = 0;
        ledger[i].stamp = 0;
        ledger[i].reused_classes = 0;
        ledger[i].cls = 0;
        ledger[i].context = 0;
        ledger[i].valid = 0;
        for (uint32_t j = 0; j < LLC_WAYS; ++j)
            ledger[i].survivors[j] = 0xff;
    }
    ledger_cursor = 0;
    demand_clock = 0;
    recent_set_count = 0;
    for (uint32_t i = 0; i < 4; ++i)
        recent_demand_sets[i] = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK* current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;
    const uint32_t s = set & (LLC_SETS - 1);

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const uint8_t context = CurrentContext();
    const uint32_t start = tie_cursor[s] & (LLC_WAYS - 1);
    uint32_t victim = start;
    int best_score = -2147483647;

    for (uint32_t step = 0; step < LLC_WAYS; ++step) {
        const uint32_t candidate_way = (start + step) & (LLC_WAYS - 1);
        const uint8_t candidate = LineClass(current_set[candidate_way].address);
        int score = 0;
        for (uint32_t other_way = 0; other_way < LLC_WAYS; ++other_way) {
            if (other_way == candidate_way)
                continue;
            const uint8_t alternative = LineClass(current_set[other_way].address);
            score += global_preference[alternative][candidate];
            score += CONTEXT_WEIGHT * context_preference[context][alternative][candidate];
        }
        if (score > best_score) {
            best_score = score;
            victim = candidate_way;
        }
    }

    tie_cursor[s] = static_cast<uint8_t>((victim + 1) & (LLC_WAYS - 1));
    RecordEviction(s, victim, current_set);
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
    const uint8_t cls = LineClass(paddr >> 6);
    const bool demand = (type == 0 || type == 1);

    if (demand) {
        ++demand_clock;
        if (!hit)
            ObserveDemandReturn(s, way, cls);
        else
            MarkSurvivorDemandReuse(s, cls);
        AddDemandSet(s);
    }

    SetResidentClass(s, way, cls);
    resident_valid[s] |= static_cast<uint16_t>(1U << way);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}