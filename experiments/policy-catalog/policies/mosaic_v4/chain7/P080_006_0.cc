#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define CONTEXT_CLASSES 32
#define CONTEXT_WINDOW 4
#define EVIDENCE_DECAY_INTERVAL 4096
#define REFETCH_GAIN 2
#define RECENCY_GUARD 8
#define GHOST_BUCKETS 256
#define GHOST_ASSOC 2
#define GHOST_ENTRIES (GHOST_BUCKETS * GHOST_ASSOC)

// Each resident byte packs a four-bit LRU rank and four-bit transient hold score.
static uint8_t resident_meta[LLC_SETS * LLC_WAYS / 2];
static uint8_t transition[CONTEXT_CLASSES][CONTEXT_CLASSES];
static uint8_t context_history[CONTEXT_WINDOW];
static uint32_t history_next;
static uint32_t history_count;
static uint64_t event_count;

// Exact-line ghost evidence: demand refetches, writeback misses, and writeback hits.
static uint64_t ghost_addr[GHOST_ENTRIES];
static uint8_t ghost_score[GHOST_ENTRIES]; // demand[7:4], WB miss[3:2], WB hit[1:0]
static uint8_t ghost_state[GHOST_ENTRIES]; // bit 0 valid, bit 1 currently resident
static uint8_t ghost_next[GHOST_BUCKETS];

static uint32_t context_class(uint64_t byte_addr)
{
    uint64_t x = byte_addr >> 12;
    x ^= byte_addr >> 19;
    x ^= byte_addr >> 29;
    x *= 0x9e3779b97f4a7c15ULL;
    return (uint32_t)((x >> 59) & (CONTEXT_CLASSES - 1));
}

static uint32_t meta_index(uint32_t set, uint32_t way)
{
    return (set % LLC_SETS) * LLC_WAYS + way;
}

static uint8_t get_rank(uint32_t set, uint32_t way)
{
    const uint32_t i = meta_index(set, way);
    const uint8_t packed = resident_meta[i >> 1];
    return (uint8_t)((packed >> ((i & 1U) * 4U)) & 0x0fU);
}

static uint8_t get_hold(uint32_t set, uint32_t way)
{
    const uint32_t i = meta_index(set, way);
    const uint8_t packed = resident_meta[i >> 1];
    return (uint8_t)((packed >> (((i & 1U) * 4U) + 4U)) & 0x0fU);
}

static void set_meta(uint32_t set, uint32_t way, uint8_t rank, uint8_t hold)
{
    const uint32_t i = meta_index(set, way);
    const uint8_t shift = (uint8_t)((i & 1U) * 4U);
    const uint8_t value = (uint8_t)(((rank & 0x0fU) | ((hold & 0x0fU) << 4)) << shift);
    const uint8_t mask = (uint8_t)(0x0fU << shift);
    resident_meta[i >> 1] = (uint8_t)((resident_meta[i >> 1] & (uint8_t)~mask) | value);
}

static uint32_t ghost_bucket(uint64_t line_addr)
{
    uint64_t x = line_addr;
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (uint32_t)(x & (GHOST_BUCKETS - 1));
}

static int find_ghost(uint64_t line_addr)
{
    const uint32_t base = ghost_bucket(line_addr) * GHOST_ASSOC;
    for (uint32_t i = 0; i < GHOST_ASSOC; ++i) {
        const uint32_t e = base + i;
        if ((ghost_state[e] & 1U) && ghost_addr[e] == line_addr)
            return (int)e;
    }
    return -1;
}

static int allocate_ghost(uint64_t line_addr)
{
    const uint32_t bucket = ghost_bucket(line_addr);
    const uint32_t base = bucket * GHOST_ASSOC;
    uint32_t chosen = GHOST_ASSOC;

    for (uint32_t i = 0; i < GHOST_ASSOC; ++i) {
        if (!(ghost_state[base + i] & 1U)) {
            chosen = i;
            break;
        }
    }
    if (chosen == GHOST_ASSOC) {
        for (uint32_t n = 0; n < GHOST_ASSOC; ++n) {
            const uint32_t i = (ghost_next[bucket] + n) % GHOST_ASSOC;
            if (!(ghost_state[base + i] & 2U)) {
                chosen = i;
                break;
            }
        }
    }
    if (chosen == GHOST_ASSOC)
        chosen = ghost_next[bucket] % GHOST_ASSOC;

    ghost_next[bucket] = (uint8_t)((chosen + 1U) % GHOST_ASSOC);
    const uint32_t e = base + chosen;
    ghost_addr[e] = line_addr;
    ghost_score[e] = 0;
    ghost_state[e] = 1U;
    return (int)e;
}

static void increment_demand_evidence(uint32_t e)
{
    uint8_t value = (uint8_t)((ghost_score[e] >> 4) & 0x0fU);
    if (value < 15U)
        ++value;
    ghost_score[e] = (uint8_t)((ghost_score[e] & 0x0fU) | (value << 4));
}

static void increment_wb_miss_evidence(uint32_t e)
{
    uint8_t value = (uint8_t)((ghost_score[e] >> 2) & 0x03U);
    if (value < 3U)
        ++value;
    ghost_score[e] = (uint8_t)((ghost_score[e] & 0xf3U) | (value << 2));
}

static void increment_wb_hit_evidence(uint32_t e)
{
    uint8_t value = (uint8_t)(ghost_score[e] & 0x03U);
    if (value < 3U)
        ++value;
    ghost_score[e] = (uint8_t)((ghost_score[e] & 0xfcU) | value);
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < LLC_SETS * LLC_WAYS / 2; ++i)
        resident_meta[i] = 0;
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            set_meta(set, way, (uint8_t)way, 0);

    for (uint32_t from = 0; from < CONTEXT_CLASSES; ++from)
        for (uint32_t to = 0; to < CONTEXT_CLASSES; ++to)
            transition[from][to] = 0;
    for (uint32_t i = 0; i < CONTEXT_WINDOW; ++i)
        context_history[i] = 0;
    history_next = 0;
    history_count = 0;
    event_count = 0;

    for (uint32_t i = 0; i < GHOST_ENTRIES; ++i) {
        ghost_addr[i] = 0;
        ghost_score[i] = 0;
        ghost_state[i] = 0;
    }
    for (uint32_t i = 0; i < GHOST_BUCKETS; ++i)
        ghost_next[i] = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    const uint32_t s = set % LLC_SETS;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    bool have_old_candidate = false;
    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (get_rank(s, way) >= RECENCY_GUARD)
            have_old_candidate = true;

    uint32_t best_way = 0;
    uint64_t best_value = ~(uint64_t)0;
    uint64_t best_tie = ~(uint64_t)0;
    uint32_t weight_total = 0;
    for (uint32_t age = 0; age < history_count; ++age)
        weight_total += (CONTEXT_WINDOW - age) + 2U;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (have_old_candidate && get_rank(s, way) < RECENCY_GUARD)
            continue;

        const uint32_t candidate_class = context_class(current_set[way].full_addr);
        uint32_t affinity_sum = 0;
        for (uint32_t age = 0; age < history_count; ++age) {
            const uint32_t index = (history_next + CONTEXT_WINDOW - 1U - age) % CONTEXT_WINDOW;
            const uint32_t source_class = context_history[index];
            const uint32_t weight = (CONTEXT_WINDOW - age) + 2U;
            affinity_sum += (uint32_t)transition[source_class][candidate_class] * weight;
        }
        const uint32_t affinity = (weight_total == 0) ? 0U : affinity_sum / weight_total;

        uint32_t demand_evidence = 0;
        uint32_t wb_miss_evidence = 0;
        uint32_t wb_hit_evidence = 0;
        const uint64_t line_addr = current_set[way].full_addr >> 6;
        const int e = find_ghost(line_addr);
        if (e >= 0) {
            demand_evidence = (ghost_score[e] >> 4) & 0x0fU;
            wb_miss_evidence = (ghost_score[e] >> 2) & 0x03U;
            wb_hit_evidence = ghost_score[e] & 0x03U;
        }

        // The two learned signals interact: repeated refetch evidence scales
        // context affinity, while affinity scales the value of that evidence.
        const uint64_t context_value = 16U + affinity;
        const uint64_t regret_value = 16U + REFETCH_GAIN * demand_evidence
                                      + 3U * wb_hit_evidence + wb_miss_evidence;
        uint64_t value = context_value * regret_value;
        value += (uint64_t)get_hold(s, way) * context_value * 2U;

        uint64_t tie = line_addr ^ (paddr >> 6) ^ (PC >> 2);
        tie ^= ((uint64_t)s << 32) ^ ((uint64_t)way << 16) ^ type;
        tie ^= tie >> 30;
        tie *= 0xbf58476d1ce4e5b9ULL;
        tie ^= tie >> 27;
        tie *= 0x94d049bb133111ebULL;
        tie ^= tie >> 31;

        if (value < best_value || (value == best_value && tie < best_tie)) {
            best_way = way;
            best_value = value;
            best_tie = tie;
        }
    }
    return best_way;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    const uint32_t s = set % LLC_SETS;

    ++event_count;
    if ((event_count % EVIDENCE_DECAY_INTERVAL) == 0) {
        for (uint32_t from = 0; from < CONTEXT_CLASSES; ++from)
            for (uint32_t to = 0; to < CONTEXT_CLASSES; ++to)
                transition[from][to] >>= 1;
        for (uint32_t e = 0; e < GHOST_ENTRIES; ++e) {
            if (!(ghost_state[e] & 1U))
                continue;
            uint8_t score = ghost_score[e];
            uint8_t demand = (score >> 4) & 0x0fU;
            uint8_t wb_miss = (score >> 2) & 0x03U;
            if (demand != 0)
                --demand;
            if (wb_miss != 0)
                --wb_miss;
            score = (uint8_t)((score & 0x03U) | (wb_miss << 2) | (demand << 4));
            // Durable writeback-hit evidence fades more slowly than miss evidence.
            if ((event_count % (4ULL * EVIDENCE_DECAY_INTERVAL)) == 0) {
                uint8_t wb_hit = score & 0x03U;
                if (wb_hit != 0)
                    --wb_hit;
                score = (uint8_t)((score & 0xfcU) | wb_hit);
            }
            ghost_score[e] = score;
        }
    }

    // Remember the displaced line as a ghost, if this was a real replacement.
    if (!hit && way < LLC_WAYS && victim_addr != 0) {
        const uint64_t evicted_line = victim_addr >> 6;
        int old = find_ghost(evicted_line);
        if (old < 0)
            old = allocate_ghost(evicted_line);
        ghost_state[old] &= (uint8_t)~2U;
    }

    const uint64_t line_addr = paddr >> 6;
    int current = find_ghost(line_addr);
    const bool demand = (type == LOAD || type == RFO);
    const bool writeback = (type == WRITEBACK);

    if (!hit && demand && current >= 0 && !(ghost_state[current] & 2U))
        increment_demand_evidence((uint32_t)current);

    if (writeback && (hit || current >= 0)) {
        if (current < 0)
            current = allocate_ghost(line_addr);
        if (hit)
            increment_wb_hit_evidence((uint32_t)current);
        else
            increment_wb_miss_evidence((uint32_t)current);
    }

    if (current >= 0 && way < LLC_WAYS)
        ghost_state[current] |= 2U;

    if (way >= LLC_WAYS)
        return;

    // Update packed per-line LRU rank and decay the short-lived dirty exposure.
    for (uint32_t w = 0; w < LLC_WAYS; ++w) {
        const uint8_t hold = get_hold(s, w);
        if (hold != 0)
            set_meta(s, w, get_rank(s, w), (uint8_t)(hold - 1U));
    }
    const uint8_t old_rank = get_rank(s, way);
    for (uint32_t w = 0; w < LLC_WAYS; ++w) {
        if (w != way && get_rank(s, w) < old_rank)
            set_meta(s, w, (uint8_t)(get_rank(s, w) + 1U), get_hold(s, w));
    }
    uint8_t new_hold = get_hold(s, way);
    if (type == RFO)
        new_hold = 15;
    else if (type == WRITEBACK)
        new_hold = 0;
    set_meta(s, way, 0, new_hold);

    // Learn directional context transitions from demand hits; all demand
    // accesses still advance the context stream, including misses.
    if (demand) {
        if (hit) {
            const uint32_t to = context_class(paddr);
            for (uint32_t age = 0; age < history_count; ++age) {
                const uint32_t index = (history_next + CONTEXT_WINDOW - 1U - age) % CONTEXT_WINDOW;
                const uint32_t from = context_history[index];
                if (transition[from][to] != 255U)
                    ++transition[from][to];
            }
        }
        context_history[history_next] = (uint8_t)context_class(paddr);
        history_next = (history_next + 1U) % CONTEXT_WINDOW;
        if (history_count < CONTEXT_WINDOW)
            ++history_count;
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}