#include "../inc/champsim_crc2.h"

#define COHORT_WINDOW_DEMANDS 4096

static const uint32_t LLC_SETS = 2048;
static const uint32_t LLC_WAYS = 16;
static const uint32_t PAGE_RECORD_COUNT = 512;
static const uint64_t INVALID_PAGE = ~uint64_t(0);

struct PageRecord {
    uint64_t page;
    uint64_t current_footprint;
    uint64_t previous_footprint;
    uint8_t offset_score[16]; // 2 bits per 64-byte offset
};

static_assert(sizeof(PageRecord) == 40, "Unexpected PageRecord size");

static PageRecord page_records[PAGE_RECORD_COUNT];
static uint32_t resident_scores[LLC_SETS]; // 2 bits per way
static uint8_t tie_cursor[LLC_SETS];
static uint32_t demand_window_count;

static uint32_t PageIndex(uint64_t page)
{
    uint64_t mixed = page ^ (page >> 9) ^ (page >> 18) ^ (page >> 27);
    return static_cast<uint32_t>(mixed & (PAGE_RECORD_COUNT - 1));
}

static PageRecord* FindPageRecord(uint64_t page, bool create)
{
    PageRecord& record = page_records[PageIndex(page)];
    if (record.page == page)
        return &record;
    if (!create)
        return 0;

    record.page = page;
    record.current_footprint = 0;
    record.previous_footprint = 0;
    for (uint32_t i = 0; i < 16; ++i)
        record.offset_score[i] = 0;
    return &record;
}

static uint32_t GetOffsetScore(const PageRecord* record, uint32_t offset)
{
    return (record->offset_score[offset >> 2] >> ((offset & 3) * 2)) & 3;
}

static void SetOffsetScore(PageRecord* record, uint32_t offset, uint32_t score)
{
    uint32_t index = offset >> 2;
    uint32_t shift = (offset & 3) * 2;
    uint8_t mask = static_cast<uint8_t>(3u << shift);
    record->offset_score[index] = static_cast<uint8_t>(
        (record->offset_score[index] & static_cast<uint8_t>(~mask)) |
        ((score & 3u) << shift));
}

static uint32_t PopCount64(uint64_t value)
{
    uint32_t count = 0;
    while (value != 0) {
        value &= value - 1;
        ++count;
    }
    return count;
}

static void CloseDemandWindow()
{
    for (uint32_t i = 0; i < PAGE_RECORD_COUNT; ++i) {
        PageRecord& record = page_records[i];
        if (record.page == INVALID_PAGE)
            continue;

        uint64_t recurring = record.current_footprint & record.previous_footprint;
        bool multi_offset_cohort = PopCount64(recurring) >= 2;
        for (uint32_t offset = 0; offset < 64; ++offset) {
            uint32_t score = GetOffsetScore(&record, offset);
            if (multi_offset_cohort && ((recurring >> offset) & 1)) {
                if (score < 3)
                    ++score;
            } else if (score > 0) {
                --score;
            }
            SetOffsetScore(&record, offset, score);
        }

        record.previous_footprint = record.current_footprint;
        record.current_footprint = 0;
    }
    demand_window_count = 0;
}

static uint32_t ResidentScore(uint32_t set, uint32_t way)
{
    return (resident_scores[set] >> (way * 2)) & 3;
}

static void SetResidentScore(uint32_t set, uint32_t way, uint32_t score)
{
    uint32_t shift = way * 2;
    uint32_t mask = 3u << shift;
    resident_scores[set] = (resident_scores[set] & ~mask) | ((score & 3u) << shift);
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < PAGE_RECORD_COUNT; ++i) {
        page_records[i].page = INVALID_PAGE;
        page_records[i].current_footprint = 0;
        page_records[i].previous_footprint = 0;
        for (uint32_t j = 0; j < 16; ++j)
            page_records[i].offset_score[j] = 0;
    }
    for (uint32_t i = 0; i < LLC_SETS; ++i) {
        resident_scores[i] = 0;
        tie_cursor[i] = 0;
    }
    demand_window_count = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set, uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;
    uint32_t s = set & (LLC_SETS - 1);

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    uint32_t best_way = tie_cursor[s] & (LLC_WAYS - 1);
    uint32_t best_score = ResidentScore(s, best_way);
    for (uint32_t step = 1; step < LLC_WAYS; ++step) {
        uint32_t way = (tie_cursor[s] + step) & (LLC_WAYS - 1);
        uint32_t score = ResidentScore(s, way);
        if (score < best_score) {
            best_score = score;
            best_way = way;
        }
    }

    tie_cursor[s] = static_cast<uint8_t>((best_way + 1) & (LLC_WAYS - 1));
    return best_way;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t victim_addr, uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;
    (void)hit;
    if (way >= LLC_WAYS)
        return;

    uint32_t s = set & (LLC_SETS - 1);
    uint64_t page = paddr >> 12;
    uint32_t offset = static_cast<uint32_t>((paddr >> 6) & 63);
    bool demand = (type == 0 || type == 1); // LOAD or RFO
    PageRecord* record = FindPageRecord(page, demand);

    if (demand && record != 0) {
        record->current_footprint |= (uint64_t(1) << offset);
        ++demand_window_count;
        if (demand_window_count >= COHORT_WINDOW_DEMANDS)
            CloseDemandWindow();
    }

    // Demand accesses refresh their evidence; other fills may inherit existing
    // page evidence, but neither writebacks nor prefetches create evidence.
    if (record != 0)
        SetResidentScore(s, way, GetOffsetScore(record, offset));
    else
        SetResidentScore(s, way, 0);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}