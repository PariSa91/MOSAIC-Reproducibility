#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define AUDIT_ENTRIES 192
#define REF_ENTRIES 512
#define AUDIT_LIFETIME 16384
#define RECENCY_CANDIDATES 8
#define COHORT_WEIGHT 512
#define FEEDBACK_DECAY_PERIOD 4096
#define RETURN_URGENCY_SHIFT 8

// Four-bit LRU ranks: 16 ways occupy 8 bytes per set.
static uint8_t recency_rank[LLC_SETS][8];
// Four two-bit lifecycle states per byte: 0=new/unclassified,
// 1=writeback-origin awaiting a demand return, 2=returned after writeback,
// 3=established demand reuse.
static uint8_t line_state[LLC_SETS][4];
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
static uint32_t demand_clock;
static uint32_t last_decay_clock;
static uint32_t class_wins[4];
static uint32_t class_trials[4];
// Cohort 0: new or writeback-awaiting-demand. Cohort 1: a line with
// demonstrated demand reuse. Opportunities are sampled resident counts
// at demand replacement decisions; hits are actual demand hits.
static uint32_t cohort_hits[2];
static uint32_t cohort_opportunities[2];

static uint8_t pending_valid;
static uint32_t pending_set;
static uint32_t pending_way;
static uint64_t pending_victim_line;
static uint64_t pending_runner_line;
static uint8_t pending_victim_class;
static uint8_t pending_runner_class;

static uint8_t GetRank(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 1u) * 4u;
    return static_cast<uint8_t>((recency_rank[set][way >> 1] >> shift) & 0x0fu);
}

static void SetRank(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t slot = way >> 1;
    const uint32_t shift = (way & 1u) * 4u;
    const uint8_t mask = static_cast<uint8_t>(0x0fu << shift);
    recency_rank[set][slot] = static_cast<uint8_t>(
        (recency_rank[set][slot] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 0x0fu) << shift));
}

static void TouchRank(uint32_t set, uint32_t way)
{
    const uint8_t old_rank = GetRank(set, way);
    for (uint32_t i = 0; i < LLC_WAYS; ++i) {
        if (GetRank(set, i) < old_rank)
            SetRank(set, i, static_cast<uint8_t>(GetRank(set, i) + 1u));
    }
    SetRank(set, way, 0);
}

static uint8_t GetState(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3u) * 2u;
    return static_cast<uint8_t>((line_state[set][way >> 2] >> shift) & 3u);
}

static void SetState(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t slot = way >> 2;
    const uint32_t shift = (way & 3u) * 2u;
    const uint8_t mask = static_cast<uint8_t>(3u << shift);
    line_state[set][slot] = static_cast<uint8_t>(
        (line_state[set][slot] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 3u) << shift));
}

static uint32_t HashLine(uint64_t line)
{
    line ^= line >> 30;
    line *= 0xbf58476d1ce4e5b9ULL;
    line ^= line >> 27;
    line *= 0x94d049bb133111ebULL;
    line ^= line >> 31;
    return static_cast<uint32_t>(line) & (REF_ENTRIES - 1u);
}

static void ClearRef(uint64_t line, uint32_t index, uint16_t generation, uint8_t role)
{
    const uint32_t slot = HashLine(line);
    const uint16_t expected = static_cast<uint16_t>(index | (static_cast<uint16_t>(role) << 8));
    if (refs[slot].index_role == expected && refs[slot].generation == generation) {
        refs[slot].index_role = 0xffffu;
        refs[slot].generation = 0;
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
    const uint32_t slot = HashLine(line);
    refs[slot].index_role = static_cast<uint16_t>(index | (static_cast<uint16_t>(role) << 8));
    refs[slot].generation = generation;
}

static void DecayEvidence(void)
{
    for (uint32_t c = 0; c < 4; ++c) {
        class_wins[c] >>= 1;
        class_trials[c] >>= 1;
    }
    for (uint32_t c = 0; c < 2; ++c) {
        cohort_hits[c] >>= 1;
        cohort_opportunities[c] >>= 1;
    }
}

static void UpdatePairEvidence(uint8_t winner, uint8_t loser, uint32_t age)
{
    if (winner == loser)
        return;

    // A prompt demand return is stronger evidence of foregone demand value.
    // Late returns still count, but with less weight.
    const uint32_t bounded_age = (age < AUDIT_LIFETIME) ? age : AUDIT_LIFETIME;
    const uint32_t weight = 1u + ((AUDIT_LIFETIME - bounded_age) >> RETURN_URGENCY_SHIFT);
    class_wins[winner] += weight;
    class_trials[winner] += weight;
    class_trials[loser] += weight;
}

static void ResolveDemandReturn(uint64_t line)
{
    const uint32_t slot = HashLine(line);
    const uint16_t packed = refs[slot].index_role;
    if (packed == 0xffffu)
        return;

    const uint32_t index = packed & 0xffu;
    const uint8_t role = static_cast<uint8_t>((packed >> 8) & 1u);
    if (index >= AUDIT_ENTRIES)
        return;

    AuditEntry &entry = audits[index];
    if (!entry.active || refs[slot].generation != entry.generation)
        return;

    const uint64_t expected_line = role ? entry.runner_line : entry.victim_line;
    if (line != expected_line)
        return;

    if (static_cast<uint32_t>(demand_clock - entry.born) > AUDIT_LIFETIME) {
        ClearAuditRefs(index);
        entry.active = 0;
        return;
    }

    const uint8_t victim_class = entry.classes & 3u;
    const uint8_t runner_class = (entry.classes >> 2) & 3u;
    UpdatePairEvidence(role ? runner_class : victim_class,
                       role ? victim_class : runner_class,
                       demand_clock - entry.born);
    ClearAuditRefs(index);
    entry.active = 0;
}

static void RecordAudit(uint64_t victim_line, uint64_t runner_line,
                        uint8_t victim_class, uint8_t runner_class)
{
    if (victim_line == runner_line)
        return;

    const uint32_t index = audit_cursor;
    audit_cursor = (audit_cursor + 1u) % AUDIT_ENTRIES;
    AuditEntry &entry = audits[index];
    ClearAuditRefs(index);

    uint16_t generation = static_cast<uint16_t>(entry.generation + 1u);
    if (generation == 0)
        generation = 1;
    entry.victim_line = victim_line;
    entry.runner_line = runner_line;
    entry.born = demand_clock;
    entry.generation = generation;
    entry.classes = static_cast<uint8_t>((victim_class & 3u) | ((runner_class & 3u) << 2));
    entry.active = 1;
    AddRef(victim_line, index, generation, 0);
    AddRef(runner_line, index, generation, 1);
}

static uint32_t PairScore(uint8_t cls)
{
    static const uint8_t prior_wins[4] = {1, 3, 1, 3};
    const uint32_t prior_trials = 16;
    return ((class_wins[cls] + prior_wins[cls]) * 1024u) /
           (class_trials[cls] + prior_trials);
}

static uint32_t CohortScore(uint8_t cls)
{
    const uint32_t cohort = (cls >= 2u) ? 1u : 0u;
    const uint32_t prior_hits = cohort ? 2u : 1u;
    const uint32_t prior_opportunities = cohort ? 8u : 16u;
    const uint32_t hits = cohort_hits[cohort] + prior_hits;
    const uint32_t total = hits + cohort_opportunities[cohort] + prior_opportunities;
    return (hits * 1024u) / total;
}

static uint32_t JointScore(uint8_t cls)
{
    // Regret preference is multiplied by observed demand yield per sampled
    // resident opportunity; COHORT_WEIGHT tunes the balance without a gate.
    return PairScore(cls) * (CohortScore(cls) * COHORT_WEIGHT + 1u);
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < 8; ++i)
            recency_rank[set][i] = static_cast<uint8_t>((i * 0x10u) | ((i * 2u + 1u) & 0x0fu));
        for (uint32_t i = 0; i < 4; ++i)
            line_state[set][i] = 0;
        tie_pointer[set] = 0;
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
        refs[i].index_role = 0xffffu;
        refs[i].generation = 0;
    }
    for (uint32_t i = 0; i < 4; ++i) {
        class_wins[i] = 0;
        class_trials[i] = 0;
    }
    for (uint32_t i = 0; i < 2; ++i) {
        cohort_hits[i] = 0;
        cohort_opportunities[i] = 0;
    }

    audit_cursor = 0;
    demand_clock = 0;
    last_decay_clock = 0;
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

    const uint8_t is_demand = (type == LOAD || type == RFO);
    if (is_demand) {
        uint32_t sampled[2] = {0, 0};
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint8_t cls = GetState(set, way);
            ++sampled[(cls >= 2u) ? 1u : 0u];
        }
        cohort_opportunities[0] += sampled[0];
        cohort_opportunities[1] += sampled[1];
    }

    const uint32_t start = tie_pointer[set] & (LLC_WAYS - 1u);
    uint32_t victim = LLC_WAYS;
    uint32_t runner = LLC_WAYS;
    uint32_t victim_score = 0xffffffffu;
    uint32_t runner_score = 0xffffffffu;

    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (start + offset) & (LLC_WAYS - 1u);
        if (GetRank(set, way) < LLC_WAYS - RECENCY_CANDIDATES)
            continue;
        const uint32_t score = JointScore(GetState(set, way));
        if (score < victim_score) {
            runner = victim;
            runner_score = victim_score;
            victim = way;
            victim_score = score;
        } else if (score < runner_score) {
            runner = way;
            runner_score = score;
        }
    }

    if (victim >= LLC_WAYS)
        victim = 0;
    if (runner >= LLC_WAYS)
        runner = (victim + 1u) & (LLC_WAYS - 1u);

    tie_pointer[set] = static_cast<uint8_t>((victim + 1u) & (LLC_WAYS - 1u));
    if (is_demand) {
        pending_valid = 1;
        pending_set = set;
        pending_way = victim;
        // BLOCK.address is the full line address in this replay interface.
        pending_victim_line = current_set[victim].address;
        pending_runner_line = current_set[runner].address;
        pending_victim_class = GetState(set, victim);
        pending_runner_class = GetState(set, runner);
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
    const uint8_t old_state = GetState(set, way);

    if (is_demand) {
        ResolveDemandReturn(line);
        if (hit) {
            const uint32_t cohort = (old_state >= 2u) ? 1u : 0u;
            ++cohort_hits[cohort];
        }
        ++demand_clock;
        if (demand_clock - last_decay_clock >= FEEDBACK_DECAY_PERIOD) {
            DecayEvidence();
            last_decay_clock = demand_clock;
        }
    }

    if (!hit && is_demand && pending_valid && pending_set == set && pending_way == way) {
        RecordAudit(pending_victim_line, pending_runner_line,
                    pending_victim_class, pending_runner_class);
    }
    pending_valid = 0;

    if (type == WRITEBACK) {
        // A writeback does not earn demand credit. Preserve demonstrated
        // demand value, but mark an unredeemed line as awaiting a demand return.
        if (old_state >= 2u)
            SetState(set, way, 3);
        else
            SetState(set, way, 1);
    } else if (is_demand && hit) {
        if (old_state == 1u)
            SetState(set, way, 2);
        else if (old_state == 0u || old_state == 2u)
            SetState(set, way, 3);
    } else if (!hit) {
        SetState(set, way, (type == WRITEBACK) ? 1u : 0u);
    }

    TouchRank(set, way);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}