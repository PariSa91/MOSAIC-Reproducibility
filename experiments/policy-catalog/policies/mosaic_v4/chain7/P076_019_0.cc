#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define PAGE_BUCKETS 448
#define PAGE_ASSOC 4
#define DRAIN_EVENTS 64
#define RECURRING_BURST_THRESHOLD 2
#define DEMAND_EPOCH_HITS 256

struct PageCohort {
    uint64_t page;
    uint32_t last_wb_event;
    uint8_t demand_yield;
    uint8_t wb_hits;
    uint8_t valid;
    uint8_t demand_epoch;
};

static_assert(sizeof(PageCohort) == 16, "PageCohort metadata layout changed");

// The table, bucket cursors, and per-set tie cursors use less than 32 KiB.
static PageCohort page_table[PAGE_BUCKETS][PAGE_ASSOC];
static uint8_t bucket_next[PAGE_BUCKETS];
static uint8_t set_tie_cursor[LLC_SETS];
static uint32_t nonwb_events;
static uint32_t demand_hits_in_epoch;
static uint8_t global_demand_epoch;

static uint64_t mix64(uint64_t x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

static uint32_t page_bucket(uint64_t page)
{
    return (uint32_t)(mix64(page) % PAGE_BUCKETS);
}

static bool cohort_active(const PageCohort *entry)
{
    if (!entry->valid || (entry->wb_hits & 0x0fU) == 0)
        return false;
    return (uint32_t)(nonwb_events - entry->last_wb_event) < DRAIN_EVENTS;
}

static uint8_t effective_yield(const PageCohort *entry)
{
    const uint8_t delta = (uint8_t)(global_demand_epoch - entry->demand_epoch);
    if (delta >= 8)
        return 0;
    return (uint8_t)(entry->demand_yield >> delta);
}

static void normalize_yield(PageCohort *entry)
{
    entry->demand_yield = effective_yield(entry);
    entry->demand_epoch = global_demand_epoch;
}

static PageCohort *find_page(uint64_t page)
{
    const uint32_t bucket = page_bucket(page);
    for (uint32_t i = 0; i < PAGE_ASSOC; ++i) {
        PageCohort *entry = &page_table[bucket][i];
        if (entry->valid && entry->page == page)
            return entry;
    }
    return 0;
}

static PageCohort *get_or_create_page(uint64_t page)
{
    const uint32_t bucket = page_bucket(page);
    for (uint32_t i = 0; i < PAGE_ASSOC; ++i) {
        PageCohort *entry = &page_table[bucket][i];
        if (entry->valid && entry->page == page)
            return entry;
    }

    uint32_t chosen = PAGE_ASSOC;
    for (uint32_t i = 0; i < PAGE_ASSOC; ++i) {
        if (!page_table[bucket][i].valid) {
            chosen = i;
            break;
        }
    }

    // Recycle a drained cohort before displacing one that is still active.
    if (chosen == PAGE_ASSOC) {
        for (uint32_t n = 0; n < PAGE_ASSOC; ++n) {
            const uint32_t i = (bucket_next[bucket] + n) % PAGE_ASSOC;
            if (!cohort_active(&page_table[bucket][i])) {
                chosen = i;
                break;
            }
        }
    }
    if (chosen == PAGE_ASSOC)
        chosen = bucket_next[bucket] % PAGE_ASSOC;

    bucket_next[bucket] = (uint8_t)((chosen + 1) % PAGE_ASSOC);
    PageCohort *entry = &page_table[bucket][chosen];
    entry->page = page;
    entry->last_wb_event = 0;
    entry->demand_yield = 0;
    entry->wb_hits = 0;
    entry->valid = 1;
    entry->demand_epoch = global_demand_epoch;
    return entry;
}

static void advance_demand_epoch(void)
{
    ++global_demand_epoch;
    if (global_demand_epoch == 0) {
        // Clear lazy-aging ambiguity when the compact epoch counter wraps.
        for (uint32_t b = 0; b < PAGE_BUCKETS; ++b) {
            for (uint32_t i = 0; i < PAGE_ASSOC; ++i) {
                page_table[b][i].demand_yield = 0;
                page_table[b][i].demand_epoch = 0;
            }
        }
    }
}

static uint64_t victim_tie(uint64_t page, uint32_t set, uint8_t cursor)
{
    uint64_t value = mix64(page ^ ((uint64_t)set << 32));
    value ^= mix64((uint64_t)cursor + 0x9e3779b97f4a7c15ULL);
    value = mix64(value);
    const uint32_t rotate = cursor & 63U;
    return (value << rotate) | (value >> ((64U - rotate) & 63U));
}

void InitReplacementState()
{
    for (uint32_t b = 0; b < PAGE_BUCKETS; ++b) {
        bucket_next[b] = 0;
        for (uint32_t i = 0; i < PAGE_ASSOC; ++i) {
            page_table[b][i].page = 0;
            page_table[b][i].last_wb_event = 0;
            page_table[b][i].demand_yield = 0;
            page_table[b][i].wb_hits = 0;
            page_table[b][i].valid = 0;
            page_table[b][i].demand_epoch = 0;
        }
    }
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        set_tie_cursor[set] = 0;
    nonwb_events = 0;
    demand_hits_in_epoch = 0;
    global_demand_epoch = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    const uint32_t s = set % LLC_SETS;
    const uint8_t cursor = set_tie_cursor[s];
    uint32_t best_way = 0;
    bool best_active = true;
    uint8_t best_yield = 255;
    uint8_t best_wb_hits = 255;
    uint8_t best_recurrence = 255;
    uint64_t best_tie = UINT64_MAX;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        // full_addr is a byte address; cohort identity is the physical page.
        const uint64_t page = current_set[way].full_addr >> 12;
        const PageCohort *entry = find_page(page);
        const bool active = entry != 0 && cohort_active(entry);
        const uint8_t yield = entry != 0 ? effective_yield(entry) : 0;
        const uint8_t wb_hits = active ? (entry->wb_hits & 0x0fU) : 0;
        const uint8_t recurrence = entry != 0 ? (entry->wb_hits >> 4) : 0;
        const uint64_t tie = victim_tie(page, s, cursor);

        // Recent drain activity leads; repeated completed bursts retain value
        // beyond that window, then demand yield ranks the remaining candidates.
        if (active < best_active ||
            (active == best_active && recurrence < best_recurrence) ||
            (active == best_active && recurrence == best_recurrence && yield < best_yield) ||
            (active == best_active && recurrence == best_recurrence &&
             yield == best_yield && active && wb_hits < best_wb_hits) ||
            (active == best_active && recurrence == best_recurrence && yield == best_yield &&
             (!active || wb_hits == best_wb_hits) && tie < best_tie)) {
            best_way = way;
            best_active = active;
            best_yield = yield;
            best_wb_hits = wb_hits;
            best_recurrence = recurrence;
            best_tie = tie;
        }
    }

    // Rotate tie ordering across replacement decisions in this set.
    set_tie_cursor[s] = (uint8_t)(cursor + 1);
    return best_way;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)set;
    (void)way;
    (void)PC;
    (void)victim_addr;

    if (type != WRITEBACK)
        ++nonwb_events;

    if ((type == LOAD || type == RFO) && hit) {
        ++demand_hits_in_epoch;
        if (demand_hits_in_epoch >= DEMAND_EPOCH_HITS) {
            demand_hits_in_epoch = 0;
            advance_demand_epoch();
        }

        PageCohort *entry = get_or_create_page(paddr >> 12);
        normalize_yield(entry);
        if (entry->demand_yield != 255)
            ++entry->demand_yield;
    }

    // Only a writeback hit starts or extends an ownership-drain cohort.
    if (type == WRITEBACK && hit) {
        PageCohort *entry = get_or_create_page(paddr >> 12);
        const uint8_t prior_burst = entry->wb_hits & 0x0fU;
        uint8_t recurrence = (entry->wb_hits >> 4) & 0x0fU;
        if (!cohort_active(entry)) {
            // Count a completed, sufficiently evidenced burst before starting
            // the next one; retain this long-term signal after drain protection ends.
            if (prior_burst >= RECURRING_BURST_THRESHOLD && recurrence < 15)
                ++recurrence;
            entry->wb_hits = (uint8_t)(recurrence << 4);
        }
        uint8_t burst = entry->wb_hits & 0x0fU;
        if (burst < 15)
            ++burst;
        entry->wb_hits = (uint8_t)((entry->wb_hits & 0xf0U) | burst);
        entry->last_wb_event = nonwb_events;
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}