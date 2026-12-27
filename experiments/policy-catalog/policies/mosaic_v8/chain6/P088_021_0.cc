#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define AUDIT_ENTRIES 1024
#define REF_ENTRIES 8192
#define AUDIT_LIFETIME 16384
#define RECENCY_CANDIDATES 16

static uint8_t way_classes[LLC_SETS][4];
static uint8_t recency_rank[LLC_SETS][LLC_WAYS];
static uint8_t tie_pointer[LLC_SETS];

struct AuditEntry {
    uint64_t victim_line;
    uint64_t runner_line;
    uint32_t born;
    uint16_t generation;
    uint8_t classes;
    uint8_t active;
};

struct RefEntry {
    uint16_t index_role;
    uint16_t generation;
};

static AuditEntry audits[AUDIT_ENTRIES];
static RefEntry refs[REF_ENTRIES];
static uint32_t audit_cursor;
static uint32_t demand_fill_clock;
static uint32_t last_feedback_decay_clock;
static const uint32_t FEEDBACK_DECAY_PERIOD = 4096;
#define PAIR_PRIOR 4
static uint32_t pair_wins[4][4];
static uint32_t pair_trials[4][4];

// A single core issues GetVictimInSet immediately before the corresponding fill.
static uint8_t pending_valid;
static uint32_t pending_set;
static uint32_t pending_way;
static uint64_t pending_victim_line;
static uint64_t pending_runner_line;
static uint8_t pending_victim_class;
static uint8_t pending_runner_class;

static uint8_t GetClass(uint32_t set, uint32_t way)
{
    const uint32_t slot = way >> 2;
    const uint32_t shift = (way & 3) * 2;
    return static_cast<uint8_t>((way_classes[set][slot] >> shift) & 3);
}

static void SetClass(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t slot = way >> 2;
    const uint32_t shift = (way & 3) * 2;
    const uint8_t mask = static_cast<uint8_t>(3u << shift);
    way_classes[set][slot] = static_cast<uint8_t>(
        (way_classes[set][slot] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 3) << shift));
}

static uint32_t HashLine(uint64_t line)
{
    line ^= line >> 30;
    line *= 0xbf58476d1ce4e5b9ULL;
    line ^= line >> 27;
    line *= 0x94d049bb133111ebULL;
    line ^= line >> 31;
    const uint32_t bucket = static_cast<uint32_t>(line) & ((REF_ENTRIES / 4) - 1);
    return bucket * 4;
}

static void ClearRef(uint64_t line, uint32_t index, uint16_t generation, uint8_t role)
{
    const uint32_t base = HashLine(line);
    const uint16_t expected = static_cast<uint16_t>(index | (static_cast<uint16_t>(role) << 9));
    for (uint32_t n = 0; n < 4; ++n) {
        const uint32_t slot = base + n;
        if (refs[slot].index_role == expected && refs[slot].generation == generation) {
            refs[slot].index_role = 0xffff;
            refs[slot].generation = 0;
            return;
        }
    }
}

static void ClearAuditRefs(uint32_t index)
{
    AuditEntry &entry = audits[index];
    if (!entry.active)
        return;
    ClearRef(entry.victim_line, index, entry.generation, 0);
    ClearRef(entry.runner_line, index, entry.generation, 1);
}

static void AddRef(uint64_t line, uint32_t index, uint16_t generation, uint8_t role)
{
    const uint32_t base = HashLine(line);
    uint32_t chosen = base;
    uint32_t oldest_age = 0;
    bool found_empty = false;

    for (uint32_t n = 0; n < 4; ++n) {
        const uint32_t slot = base + n;
        const uint16_t packed = refs[slot].index_role;
        bool live = false;
        if (packed != 0xffff) {
            const uint32_t old_index = packed & 0x1ff;
            if (old_index < AUDIT_ENTRIES) {
                const AuditEntry &old_entry = audits[old_index];
                live = old_entry.active && old_entry.generation == refs[slot].generation;
                if (live) {
                    const uint32_t age = demand_fill_clock - old_entry.born;
                    if (age >= oldest_age) {
                        oldest_age = age;
                        chosen = slot;
                    }
                }
            }
        }
        if (!live) {
            chosen = slot;
            found_empty = true;
            break;
        }
    }

    (void)found_empty;
    refs[chosen].index_role = static_cast<uint16_t>(index | (static_cast<uint16_t>(role) << 9));
    refs[chosen].generation = generation;
}

static uint32_t FindRef(uint64_t line)
{
    const uint32_t base = HashLine(line);
    for (uint32_t n = 0; n < 4; ++n) {
        const uint32_t slot = base + n;
        const uint16_t packed = refs[slot].index_role;
        if (packed == 0xffff)
            continue;
        const uint32_t index = packed & 0x1ff;
        const uint8_t role = static_cast<uint8_t>((packed >> 9) & 1);
        if (index >= AUDIT_ENTRIES)
            continue;
        const AuditEntry &entry = audits[index];
        if (!entry.active || refs[slot].generation != entry.generation)
            continue;
        const uint64_t expected_line = role ? entry.runner_line : entry.victim_line;
        if (line == expected_line)
            return slot;
    }
    return REF_ENTRIES;
}

static void IncrementClassCounters(uint8_t winner, uint8_t loser)
{
    if (winner == loser)
        return;

    if (pair_trials[winner][loser] > 0xfffffff0u ||
        pair_trials[loser][winner] > 0xfffffff0u) {
        pair_trials[winner][loser] >>= 1;
        pair_trials[loser][winner] >>= 1;
        pair_wins[winner][loser] >>= 1;
        pair_wins[loser][winner] >>= 1;
    }
    ++pair_trials[winner][loser];
    ++pair_trials[loser][winner];
    ++pair_wins[winner][loser];
}

static void DecayClassCounters()
{
    for (uint32_t a = 0; a < 4; ++a) {
        for (uint32_t b = 0; b < 4; ++b) {
            pair_trials[a][b] >>= 1;
            pair_wins[a][b] >>= 1;
        }
    }
}

static void ResolveDemandReturn(uint64_t line)
{
    const uint32_t slot = FindRef(line);
    if (slot == REF_ENTRIES)
        return;
    const uint16_t packed = refs[slot].index_role;

    const uint32_t index = packed & 0x1ff;
    const uint8_t role = static_cast<uint8_t>((packed >> 9) & 1);
    if (index >= AUDIT_ENTRIES)
        return;

    AuditEntry &entry = audits[index];
    if (!entry.active || refs[slot].generation != entry.generation)
        return;

    const uint64_t expected_line = role ? entry.runner_line : entry.victim_line;
    if (line != expected_line)
        return;

    if (static_cast<uint32_t>(demand_fill_clock - entry.born) > AUDIT_LIFETIME) {
        ClearAuditRefs(index);
        entry.active = 0;
        return;
    }

    const uint8_t victim_class = entry.classes & 3;
    const uint8_t runner_class = (entry.classes >> 2) & 3;
    const uint8_t winner = role ? runner_class : victim_class;
    const uint8_t loser = role ? victim_class : runner_class;
    IncrementClassCounters(winner, loser);
    ClearAuditRefs(index);
    entry.active = 0;
}

static void RecordAudit(uint64_t victim_line, uint64_t runner_line,
                        uint8_t victim_class, uint8_t runner_class)
{
    if (victim_line == runner_line)
        return;

    const uint32_t index = audit_cursor;
    audit_cursor = (audit_cursor + 1) & (AUDIT_ENTRIES - 1);
    AuditEntry &entry = audits[index];
    ClearAuditRefs(index);

    uint16_t generation = static_cast<uint16_t>(entry.generation + 1);
    if (generation == 0)
        generation = 1;

    entry.victim_line = victim_line;
    entry.runner_line = runner_line;
    entry.born = demand_fill_clock;
    entry.generation = generation;
    entry.classes = static_cast<uint8_t>((victim_class & 3) | ((runner_class & 3) << 2));
    entry.active = 1;
    AddRef(victim_line, index, generation, 0);
    AddRef(runner_line, index, generation, 1);
}

static uint32_t ClassScore(uint8_t cls)
{
    // Average matchup-specific posterior performance; unseen matchups stay neutral.
    uint32_t total = 0;
    for (uint32_t opponent = 0; opponent < 4; ++opponent) {
        if (opponent == cls)
            continue;
        total += ((pair_wins[cls][opponent] + PAIR_PRIOR) * 1024u) /
                 (pair_trials[cls][opponent] + 2u * PAIR_PRIOR);
    }
    return total / 3u;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 4; ++i)
            way_classes[set][i] = 0;
        tie_pointer[set] = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            recency_rank[set][way] = static_cast<uint8_t>(way);
    }

    for (uint32_t i = 0; i < AUDIT_ENTRIES; ++i) {
        audits[i].victim_line = 0;
        audits[i].runner_line = 0;
        audits[i].born = 0;
        audits[i].generation = 0;
        audits[i].classes = 0;
        audits[i].active = 0;
    }
    for (uint32_t i = 0; i < REF_ENTRIES; ++i) {
        refs[i].index_role = 0xffff;
        refs[i].generation = 0;
    }
    for (uint32_t a = 0; a < 4; ++a) {
        for (uint32_t b = 0; b < 4; ++b) {
            pair_wins[a][b] = 0;
            pair_trials[a][b] = 0;
        }
    }

    audit_cursor = 0;
    demand_fill_clock = 0;
    last_feedback_decay_clock = 0;
    pending_valid = 0;
    pending_set = 0;
    pending_way = 0;
    pending_victim_line = 0;
    pending_runner_line = 0;
    pending_victim_class = 0;
    pending_runner_class = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;

    pending_valid = 0;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    uint32_t scores[LLC_WAYS];
    uint32_t start = tie_pointer[set] & (LLC_WAYS - 1);
    uint32_t victim = start;
    uint32_t victim_score = UINT32_MAX;

    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        if (recency_rank[set][way] < LLC_WAYS - RECENCY_CANDIDATES)
            continue;
        scores[way] = ClassScore(GetClass(set, way));
        if (scores[way] < victim_score) {
            victim_score = scores[way];
            victim = way;
        }
    }

    uint32_t runner = victim;
    uint32_t runner_score = UINT32_MAX;
    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1);
        if (way == victim || recency_rank[set][way] < LLC_WAYS - RECENCY_CANDIDATES)
            continue;
        if (scores[way] < runner_score) {
            runner_score = scores[way];
            runner = way;
        }
    }

    tie_pointer[set] = static_cast<uint8_t>((victim + 1) & (LLC_WAYS - 1));

    if (type == LOAD || type == RFO) {
        pending_valid = 1;
        pending_set = set;
        pending_way = victim;
        pending_victim_line = current_set[victim].address;
        pending_runner_line = current_set[runner].address;
        pending_victim_class = GetClass(set, victim);
        pending_runner_class = GetClass(set, runner);
    }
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

    const uint64_t line = paddr >> 6;
    const uint8_t is_demand = (type == LOAD || type == RFO);

    if (is_demand) {
        ResolveDemandReturn(line);
        if (!hit) {
            ++demand_fill_clock;
            if (demand_fill_clock - last_feedback_decay_clock >= FEEDBACK_DECAY_PERIOD) {
                DecayClassCounters();
                last_feedback_decay_clock = demand_fill_clock;
            }
        }
    }

    if (!hit && is_demand && pending_valid && pending_set == set && pending_way == way) {
        RecordAudit(pending_victim_line, pending_runner_line,
                    pending_victim_class, pending_runner_class);
    }
    pending_valid = 0;

    if (type == WRITEBACK) {
        const uint8_t old_class = GetClass(set, way);
        SetClass(set, way, old_class == 3 ? 3 : 2);
    } else if (is_demand && hit) {
        const uint8_t old_class = GetClass(set, way);
        SetClass(set, way, (old_class == 2 || old_class == 3) ? 3 : 1);
    } else if (!hit) {
        // New demand and prefetch fills begin unresolved; writeback fills begin in class 2.
        SetClass(set, way, type == WRITEBACK ? 2 : 0);
    }

    const uint8_t old_rank = recency_rank[set][way];
    for (uint32_t i = 0; i < LLC_WAYS; ++i) {
        if (recency_rank[set][i] < old_rank)
            ++recency_rank[set][i];
    }
    recency_rank[set][way] = 0;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}