#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define LEDGER_BUCKETS 2048
#define LEDGER_WAYS 4
#define LEDGER_ENTRIES (LEDGER_BUCKETS * LEDGER_WAYS)
#define WB_REGRET_WEIGHT 2
#define REGRET_DECAY_INTERVAL 262144
#define REGRET_RECENCY_FLOOR 8

// Per-set recency is an eligibility safeguard and a tie-breaker; regret remains primary.
static uint8_t recency[LLC_SETS][LLC_WAYS];

// Four entries per bucket: exact line address, packed regret, and status.
static uint64_t ledger_addr[LEDGER_ENTRIES];
static uint8_t ledger_score[LEDGER_ENTRIES]; // low nibble: demand, high nibble: writeback
static uint8_t ledger_meta[LEDGER_ENTRIES];  // valid, resident, and 2-bit recent-WB risk
static uint8_t bucket_next[LEDGER_BUCKETS];
static uint64_t update_count;
static uint64_t demand_count;
static uint64_t last_demand_decay;
#define SET_REGRET_FAST_WINDOW 4
static uint32_t ledger_evict_tick[LEDGER_ENTRIES];
static uint32_t set_demand_count[LLC_SETS];

static uint32_t ledger_bucket(uint64_t line_addr)
{
    uint64_t x = line_addr;
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (uint32_t)(x & (LEDGER_BUCKETS - 1));
}

static int find_entry(uint64_t line_addr)
{
    const uint32_t base = ledger_bucket(line_addr) * LEDGER_WAYS;
    for (uint32_t i = 0; i < LEDGER_WAYS; ++i) {
        const uint32_t index = base + i;
        if ((ledger_meta[index] & 1U) && ledger_addr[index] == line_addr)
            return (int)index;
    }
    return -1;
}

static int allocate_entry(uint64_t line_addr)
{
    const uint32_t bucket = ledger_bucket(line_addr);
    const uint32_t base = bucket * LEDGER_WAYS;
    uint32_t chosen = LEDGER_WAYS;

    for (uint32_t i = 0; i < LEDGER_WAYS; ++i) {
        if (!(ledger_meta[base + i] & 1U)) {
            chosen = i;
            break;
        }
    }

    if (chosen == LEDGER_WAYS) {
        // Prefer discarding an old ghost over forgetting a tracked resident.
        for (uint32_t n = 0; n < LEDGER_WAYS; ++n) {
            const uint32_t i = (bucket_next[bucket] + n) & (LEDGER_WAYS - 1);
            if (!(ledger_meta[base + i] & 2U)) {
                chosen = i;
                break;
            }
        }
    }

    if (chosen == LEDGER_WAYS)
        chosen = bucket_next[bucket] & (LEDGER_WAYS - 1);

    bucket_next[bucket] = (uint8_t)((chosen + 1) & (LEDGER_WAYS - 1));
    const uint32_t index = base + chosen;
    ledger_addr[index] = line_addr;
    ledger_score[index] = 0;
    ledger_meta[index] = 1U;
    return (int)index;
}

static void decay_ledger()
{
    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i) {
        if (!(ledger_meta[i] & 1U))
            continue;
        uint8_t writeback = (ledger_score[i] >> 4) & 0x0fU;
        if (writeback != 0)
            --writeback;
        ledger_score[i] = (uint8_t)((ledger_score[i] & 0x0fU) | (writeback << 4));
        uint8_t risk = (ledger_meta[i] >> 2) & 3U;
        if (risk != 0) {
            --risk;
            ledger_meta[i] = (uint8_t)((ledger_meta[i] & 0xf3U) | (risk << 2));
        }
    }
}

static void decay_demand_regret()
{
    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i) {
        if (!(ledger_meta[i] & 1U))
            continue;
        uint8_t demand = ledger_score[i] & 0x0fU;
        if (demand != 0)
            --demand;
        ledger_score[i] = (uint8_t)((ledger_score[i] & 0xf0U) | demand);
    }
}

static uint64_t tie_hash(uint64_t line_addr, uint64_t paddr, uint64_t PC,
                         uint32_t set, uint32_t way, uint32_t type)
{
    uint64_t x = line_addr ^ (paddr >> 6) ^ (PC >> 2);
    x ^= ((uint64_t)set << 32) ^ ((uint64_t)way << 16) ^ type;
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i) {
        ledger_addr[i] = 0;
        ledger_score[i] = 0;
        ledger_meta[i] = 0;
    }
    for (uint32_t i = 0; i < LEDGER_BUCKETS; ++i)
        bucket_next[i] = 0;
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            recency[set][way] = (uint8_t)way;
    for (uint32_t i = 0; i < LEDGER_ENTRIES; ++i)
        ledger_evict_tick[i] = 0;
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        set_demand_count[set] = 0;
    update_count = 0;
    demand_count = 0;
    last_demand_decay = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const uint32_t s = set % LLC_SETS;
    bool has_unprotected = false;
    bool has_old_candidate = false;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint64_t line_addr = current_set[way].full_addr >> 6;
        const int index = find_entry(line_addr);
        const uint32_t risk = (index < 0) ? 0U : ((ledger_meta[index] >> 2) & 3U);
        if (risk == 0)
            has_unprotected = true;
        if (recency[s][way] >= REGRET_RECENCY_FLOOR)
            has_old_candidate = true;
    }

    uint32_t best_way = 0;
    uint32_t best_score = UINT32_MAX;
    uint8_t best_age = 0;
    uint64_t best_tie = UINT64_MAX;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint64_t line_addr = current_set[way].full_addr >> 6;
        const int index = find_entry(line_addr);
        const uint32_t risk = (index < 0) ? 0U : ((ledger_meta[index] >> 2) & 3U);
        if (has_unprotected && risk != 0)
            continue;
        if (has_old_candidate && recency[s][way] < REGRET_RECENCY_FLOOR)
            continue;

        uint32_t score = 0;
        if (index >= 0) {
            const uint8_t packed = ledger_score[index];
            const uint32_t demand = packed & 0x0fU;
            const uint32_t writeback = (packed >> 4) & 0x0fU;
            score = demand + WB_REGRET_WEIGHT * writeback;
        }
        const uint8_t age = recency[s][way];
        const uint64_t tie = tie_hash(line_addr, paddr, PC, set, way, type);
        if (score < best_score ||
            (score == best_score && age > best_age) ||
            (score == best_score && age == best_age && tie < best_tie)) {
            best_way = way;
            best_score = score;
            best_age = age;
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
    if (way < LLC_WAYS) {
        const uint8_t old_rank = recency[s][way];
        for (uint32_t w = 0; w < LLC_WAYS; ++w)
            if (recency[s][w] < old_rank)
                ++recency[s][w];
        recency[s][way] = 0;
    }

    if (type == LOAD || type == RFO) {
        ++demand_count;
        ++set_demand_count[s];
    }

    ++update_count;
    if (update_count % REGRET_DECAY_INTERVAL == 0)
        decay_ledger();
    if (demand_count - last_demand_decay >= REGRET_DECAY_INTERVAL) {
        decay_demand_regret();
        last_demand_decay = demand_count;
    }

    // victim_addr and paddr are byte addresses; ledger keys are line addresses.
    if (!hit && way < LLC_WAYS && victim_addr != 0) {
        const uint64_t evicted_line = victim_addr >> 6;
        int old_index = find_entry(evicted_line);
        if (old_index < 0)
            old_index = allocate_entry(evicted_line);
        ledger_meta[old_index] &= (uint8_t)~2U;
        ledger_evict_tick[old_index] = set_demand_count[s];
    }

    const uint64_t line_addr = paddr >> 6;
    int index = find_entry(line_addr);
    const bool demand_event = (type == LOAD || type == RFO);
    const bool writeback_event = (type == WRITEBACK);

    if (!hit && demand_event && index >= 0 && !(ledger_meta[index] & 2U)) {
        const uint32_t elapsed = (uint32_t)(set_demand_count[s] - ledger_evict_tick[index]);
        uint32_t increment = 1;
        if (elapsed <= SET_REGRET_FAST_WINDOW)
            increment = 3;
        else if (elapsed <= SET_REGRET_FAST_WINDOW * 4)
            increment = 2;

        uint8_t demand = ledger_score[index] & 0x0fU;
        if ((uint32_t)demand + increment > 15)
            demand = 15;
        else
            demand = (uint8_t)(demand + increment);
        ledger_score[index] = (uint8_t)((ledger_score[index] & 0xf0U) | demand);
    }

    // A writeback miss is direct evidence of a lost writeback hit, even if a
    // prior ledger collision removed the address; a writeback hit refreshes risk.
    if (writeback_event && (!hit || index >= 0)) {
        if (index < 0)
            index = allocate_entry(line_addr);
        uint8_t writeback = (ledger_score[index] >> 4) & 0x0fU;
        if (!hit && writeback < 15)
            ++writeback;
        ledger_score[index] = (uint8_t)((ledger_score[index] & 0x0fU) | (writeback << 4));
        ledger_meta[index] = (uint8_t)((ledger_meta[index] & 0xf3U) | (3U << 2));
    }

    if (way < LLC_WAYS) {
        index = find_entry(line_addr);
        if (index >= 0)
            ledger_meta[index] |= 2U;
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}