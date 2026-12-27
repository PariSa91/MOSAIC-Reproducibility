#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define CONTEXT_CLASSES 32
#define CONTEXT_WINDOW 8
#define RECENT_CONTEXT_BIAS 2

#define PAGE_CLASS_FROM_BYTE_ADDR(a) \
    ((uint32_t)((((((uint64_t)(a) >> 12) ^ ((uint64_t)(a) >> 19) ^ ((uint64_t)(a) >> 29)) * 0x9e3779b97f4a7c15ULL) >> 59) & (CONTEXT_CLASSES - 1)))

#define RECENCY_GUARD 8
#define TRANSITION_DECAY_INTERVAL 4096

// Per-set LRU rank is an age safeguard; transition affinity still ranks eligible victims.
static uint8_t recency[LLC_SETS][LLC_WAYS];
static uint64_t transition_updates;

// Saturating directed evidence: source context -> destination context hit.
static uint8_t transition[CONTEXT_CLASSES][CONTEXT_CLASSES];

// Recent demand-event contexts, shared across all sets.
static uint8_t context_history[CONTEXT_WINDOW];
static uint32_t history_next;
static uint32_t history_count;

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            recency[set][way] = (uint8_t)way;

    transition_updates = 0;

    for (uint32_t from = 0; from < CONTEXT_CLASSES; ++from)
        for (uint32_t to = 0; to < CONTEXT_CLASSES; ++to)
            transition[from][to] = 0;

    for (uint32_t i = 0; i < CONTEXT_WINDOW; ++i)
        context_history[i] = 0;

    history_next = 0;
    history_count = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    const uint32_t s = set % LLC_SETS;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    bool has_old_candidate = false;
    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (recency[s][way] >= RECENCY_GUARD)
            has_old_candidate = true;

    uint32_t best_way = 0;
    uint64_t best_score = UINT64_MAX;
    uint64_t best_tie = UINT64_MAX;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        // Preserve the recent half of the set; affinity chooses among older lines.
        if (has_old_candidate && recency[s][way] < RECENCY_GUARD)
            continue;

        const uint32_t candidate_class = PAGE_CLASS_FROM_BYTE_ADDR(current_set[way].full_addr);
        uint64_t score = 0;
        for (uint32_t age = 0; age < history_count; ++age) {
            const uint32_t index = (history_next + CONTEXT_WINDOW - 1 - age) % CONTEXT_WINDOW;
            const uint32_t source_class = context_history[index];
            const uint32_t weight = (CONTEXT_WINDOW - age) + RECENT_CONTEXT_BIAS;
            score += (uint64_t)transition[source_class][candidate_class] * weight;
        }

        // Address-derived tie rotation avoids a persistent way preference.
        uint64_t tie = (paddr >> 6) ^ (PC >> 2) ^ current_set[way].full_addr;
        tie ^= (uint64_t)s * 0x9e3779b97f4a7c15ULL;
        tie ^= (uint64_t)type * 0xbf58476d1ce4e5b9ULL;
        tie ^= tie >> 30;
        tie *= 0xbf58476d1ce4e5b9ULL;
        tie ^= tie >> 27;
        tie *= 0x94d049bb133111ebULL;
        tie ^= tie >> 31;

        if (score < best_score || (score == best_score && tie < best_tie)) {
            best_way = way;
            best_score = score;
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
    (void)victim_addr;

    const uint32_t s = set % LLC_SETS;

    if (way >= LLC_WAYS)
        return;

    // Maintain per-set LRU ranks as a guard against sacrificing very recent lines.
    const uint8_t old_rank = recency[s][way];
    for (uint32_t w = 0; w < LLC_WAYS; ++w)
        if (recency[s][w] < old_rank)
            ++recency[s][w];
    recency[s][way] = 0;

    // Only demand accesses advance the cross-set context stream.
    if (type != LOAD && type != RFO)
        return;

    ++transition_updates;
    if (transition_updates % TRANSITION_DECAY_INTERVAL == 0) {
        for (uint32_t from = 0; from < CONTEXT_CLASSES; ++from)
            for (uint32_t to = 0; to < CONTEXT_CLASSES; ++to)
                transition[from][to] >>= 1;
    }

    const uint32_t current_class = PAGE_CLASS_FROM_BYTE_ADDR(paddr);

    // A demand hit supplies positive transition evidence from each prior
    // context still inside the bounded demand-event window.
    if (hit) {
        for (uint32_t age = 0; age < history_count; ++age) {
            const uint32_t index = (history_next + CONTEXT_WINDOW - 1 - age) % CONTEXT_WINDOW;
            const uint32_t source_class = context_history[index];
            if (transition[source_class][current_class] != 255)
                ++transition[source_class][current_class];
        }
    }

    context_history[history_next] = (uint8_t)current_class;
    history_next = (history_next + 1) % CONTEXT_WINDOW;
    if (history_count < CONTEXT_WINDOW)
        ++history_count;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}