#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define PAGE_BUCKETS 128
#define PAGE_ASSOC 4
#define SWEEP_MIN_TURNS 2
#define WB_SAFETY_DECAY_INTERVAL 8
#define WB_SAFETY_MAX 3

struct PageSweepState {
    uint64_t page;
    uint64_t touched;
    uint64_t revisited;
    uint8_t frontier;
    uint8_t direction; // 0 unknown, 1 increasing, 2 decreasing
    uint8_t confidence;
    uint8_t valid;
};

// 512 entries x 32 bytes, plus the compact per-way safety marks and cursors,
// remains below the 32 KiB metadata budget.
static PageSweepState page_table[PAGE_BUCKETS][PAGE_ASSOC];
static uint8_t bucket_next[PAGE_BUCKETS];
static uint8_t set_tie_cursor[LLC_SETS];
static uint8_t set_decay_phase[LLC_SETS];
// Four two-bit writeback-safety marks per byte.
static uint8_t wb_safety[LLC_SETS][LLC_WAYS / 4];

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
    return (uint32_t)(mix64(page) & (PAGE_BUCKETS - 1));
}

static PageSweepState *find_page(uint64_t page)
{
    const uint32_t bucket = page_bucket(page);
    for (uint32_t i = 0; i < PAGE_ASSOC; ++i) {
        PageSweepState *entry = &page_table[bucket][i];
        if (entry->valid && entry->page == page)
            return entry;
    }
    return 0;
}

static PageSweepState *get_page(uint64_t page)
{
    const uint32_t bucket = page_bucket(page);
    for (uint32_t i = 0; i < PAGE_ASSOC; ++i) {
        PageSweepState *entry = &page_table[bucket][i];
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
    if (chosen == PAGE_ASSOC)
        chosen = bucket_next[bucket] & (PAGE_ASSOC - 1);

    bucket_next[bucket] = (uint8_t)((chosen + 1) & (PAGE_ASSOC - 1));
    PageSweepState *entry = &page_table[bucket][chosen];
    entry->page = page;
    entry->touched = 0;
    entry->revisited = 0;
    entry->frontier = 0;
    entry->direction = 0;
    entry->confidence = 0;
    entry->valid = 1;
    return entry;
}

static uint8_t get_wb_safety(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3U) * 2U;
    return (uint8_t)((wb_safety[set][way >> 2] >> shift) & 3U);
}

static void set_wb_safety(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t shift = (way & 3U) * 2U;
    const uint8_t mask = (uint8_t)(3U << shift);
    wb_safety[set][way >> 2] = (uint8_t)((wb_safety[set][way >> 2] & ~mask) |
                                         ((value & 3U) << shift));
}

static void age_set_safety(uint32_t set)
{
    ++set_decay_phase[set];
    if (set_decay_phase[set] < WB_SAFETY_DECAY_INTERVAL)
        return;

    set_decay_phase[set] = 0;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        uint8_t mark = get_wb_safety(set, way);
        if (mark != 0)
            set_wb_safety(set, way, (uint8_t)(mark - 1));
    }
}

static void observe_demand(uint64_t paddr)
{
    const uint64_t page = paddr >> 12;
    const uint32_t offset = (uint32_t)((paddr >> 6) & 63U);
    const uint64_t bit = 1ULL << offset;
    PageSweepState *entry = get_page(page);

    if (entry->touched == 0) {
        entry->frontier = (uint8_t)offset;
        entry->touched |= bit;
        return;
    }

    if (entry->direction == 0) {
        if (offset > entry->frontier) {
            entry->direction = 1;
            entry->frontier = (uint8_t)offset;
        } else if (offset < entry->frontier) {
            entry->direction = 2;
            entry->frontier = (uint8_t)offset;
        }
        entry->touched |= bit;
        return;
    }

    bool behind_frontier = false;
    if (entry->direction == 1) {
        if (offset > entry->frontier)
            entry->frontier = (uint8_t)offset;
        else if (offset < entry->frontier)
            behind_frontier = true;
    } else {
        if (offset < entry->frontier)
            entry->frontier = (uint8_t)offset;
        else if (offset > entry->frontier)
            behind_frontier = true;
    }

    // A crossing counts only when the offset was touched before; it is delayed
    // evidence that the earlier spatial work was revisited.
    if (behind_frontier && (entry->touched & bit) != 0) {
        entry->revisited |= bit;
        if (entry->confidence != 255)
            ++entry->confidence;
    }
    entry->touched |= bit;
}

static uint32_t spatial_class(const PageSweepState *entry, uint32_t offset)
{
    if (entry == 0 || !entry->valid || entry->confidence < SWEEP_MIN_TURNS ||
        entry->direction == 0)
        return 1; // no actionable sweep evidence

    const uint64_t bit = 1ULL << offset;
    if ((entry->revisited & bit) != 0)
        return 2; // preserve an offset with observed revisit evidence
    if ((entry->touched & bit) == 0)
        return 1;

    const bool behind = (entry->direction == 1)
                            ? (offset < entry->frontier)
                            : (offset > entry->frontier);
    return behind ? 0 : 1; // completed, unrevisited work is the preferred victim
}

void InitReplacementState()
{
    for (uint32_t b = 0; b < PAGE_BUCKETS; ++b) {
        bucket_next[b] = 0;
        for (uint32_t i = 0; i < PAGE_ASSOC; ++i) {
            page_table[b][i].page = 0;
            page_table[b][i].touched = 0;
            page_table[b][i].revisited = 0;
            page_table[b][i].frontier = 0;
            page_table[b][i].direction = 0;
            page_table[b][i].confidence = 0;
            page_table[b][i].valid = 0;
        }
    }
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        set_tie_cursor[set] = 0;
        set_decay_phase[set] = 0;
        for (uint32_t i = 0; i < LLC_WAYS / 4; ++i)
            wb_safety[set][i] = 0;
    }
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
    bool has_unprotected = false;
    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (get_wb_safety(s, way) == 0)
            has_unprotected = true;

    const uint8_t cursor = set_tie_cursor[s];
    uint32_t best_way = 0;
    uint32_t best_class = 3;
    uint64_t best_tie = UINT64_MAX;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (has_unprotected && get_wb_safety(s, way) != 0)
            continue;

        // BLOCK.full_addr is a byte address; page offsets are 64 lines wide.
        const uint64_t line_addr = current_set[way].full_addr >> 6;
        const uint64_t page = current_set[way].full_addr >> 12;
        const uint32_t offset = (uint32_t)(line_addr & 63U);
        const uint32_t candidate_class = spatial_class(find_page(page), offset);
        const uint64_t tie_input = line_addr ^ ((uint64_t)s << 32) ^
                                   ((uint64_t)cursor << 48) ^
                                   ((uint64_t)way * 0x9e3779b97f4a7c15ULL);
        const uint64_t tie = mix64(tie_input);

        if (candidate_class < best_class ||
            (candidate_class == best_class && tie < best_tie)) {
            best_way = way;
            best_class = candidate_class;
            best_tie = tie;
        }
    }

    ++set_tie_cursor[s];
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
    age_set_safety(s);

    if (!hit && way < LLC_WAYS)
        set_wb_safety(s, way, 0);

    if (type == WRITEBACK && hit && way < LLC_WAYS)
        set_wb_safety(s, way, WB_SAFETY_MAX);

    if (type == LOAD || type == RFO)
        observe_demand(paddr);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}