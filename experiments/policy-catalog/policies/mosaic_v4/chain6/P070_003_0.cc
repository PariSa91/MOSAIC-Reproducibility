#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

static const uint32_t HAZARD_HORIZON = 8;

// Four bits per way: zero means no active RFO exposure; 1..15 encode age 0..14.
static uint8_t line_meta[LLC_SETS][LLC_WAYS / 2];
// Eight 4-bit way indices per set: the recent-way safety envelope.
static uint8_t recent_ways[LLC_SETS][4];
// Four saturating 4-bit delay-bin counters per set.
static uint8_t delay_hist[LLC_SETS][2];
static uint8_t tie_cursor[LLC_SETS];

static uint8_t get_line_meta(uint32_t set, uint32_t way)
{
    const uint8_t packed = line_meta[set][way >> 1];
    return (way & 1) ? static_cast<uint8_t>((packed >> 4) & 0x0f)
                     : static_cast<uint8_t>(packed & 0x0f);
}

static void set_line_meta(uint32_t set, uint32_t way, uint8_t value)
{
    uint8_t &packed = line_meta[set][way >> 1];
    value &= 0x0f;
    if (way & 1)
        packed = static_cast<uint8_t>((packed & 0x0f) | (value << 4));
    else
        packed = static_cast<uint8_t>((packed & 0xf0) | value);
}

static uint8_t get_recent_way(uint32_t set, uint32_t pos)
{
    const uint8_t packed = recent_ways[set][pos >> 1];
    return (pos & 1) ? static_cast<uint8_t>((packed >> 4) & 0x0f)
                     : static_cast<uint8_t>(packed & 0x0f);
}

static void set_recent_way(uint32_t set, uint32_t pos, uint8_t way)
{
    uint8_t &packed = recent_ways[set][pos >> 1];
    if (pos & 1)
        packed = static_cast<uint8_t>((packed & 0x0f) | ((way & 0x0f) << 4));
    else
        packed = static_cast<uint8_t>((packed & 0xf0) | (way & 0x0f));
}

static void record_recent_way(uint32_t set, uint32_t way)
{
    uint32_t found = 8;
    for (uint32_t pos = 0; pos < 8; ++pos) {
        if (get_recent_way(set, pos) == way) {
            found = pos;
            break;
        }
    }

    if (found < 8) {
        for (uint32_t pos = found; pos > 0; --pos)
            set_recent_way(set, pos, get_recent_way(set, pos - 1));
    } else {
        for (uint32_t pos = 7; pos > 0; --pos)
            set_recent_way(set, pos, get_recent_way(set, pos - 1));
    }
    set_recent_way(set, 0, static_cast<uint8_t>(way));
}

static uint8_t get_hist_count(uint32_t set, uint32_t bin)
{
    const uint8_t packed = delay_hist[set][bin >> 1];
    return (bin & 1) ? static_cast<uint8_t>((packed >> 4) & 0x0f)
                     : static_cast<uint8_t>(packed & 0x0f);
}

static void increment_histogram(uint32_t set, uint32_t bin)
{
    uint8_t count = get_hist_count(set, bin);
    if (count < 15)
        ++count;

    uint8_t &packed = delay_hist[set][bin >> 1];
    if (bin & 1)
        packed = static_cast<uint8_t>((packed & 0x0f) | (count << 4));
    else
        packed = static_cast<uint8_t>((packed & 0xf0) | count);
}

static uint32_t delay_bin(uint32_t age)
{
    if (age <= 1) return 0;
    if (age <= 3) return 1;
    if (age <= 7) return 2;
    return 3;
}

static uint32_t estimate_hazard(uint32_t set, uint8_t meta)
{
    if (meta == 0)
        return 0;

    const uint32_t age = static_cast<uint32_t>(meta - 1);
    // Coarse-bin representative delays, in same-set demand references.
    static const uint8_t representative_delay[4] = { 1, 3, 6, 12 };
    uint32_t still_exposed = 0;
    uint32_t arriving_soon = 0;

    for (uint32_t bin = 0; bin < 4; ++bin) {
        const uint32_t count = get_hist_count(set, bin);
        const uint32_t delay = representative_delay[bin];
        if (delay > age) {
            still_exposed += count;
            if (delay <= age + HAZARD_HORIZON)
                arriving_soon += count;
        }
    }

    if (still_exposed == 0)
        return 0;

    // Scaled probability in [0,255], retaining useful resolution at low counts.
    return (arriving_soon * 255U + still_exposed / 2U) / still_exposed;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        tie_cursor[set] = 0;
        for (uint32_t i = 0; i < LLC_WAYS / 2; ++i)
            line_meta[set][i] = 0;
        for (uint32_t i = 0; i < 4; ++i)
            delay_hist[set][i] = 0;
        for (uint32_t pos = 0; pos < 8; ++pos)
            set_recent_way(set, pos, static_cast<uint8_t>(pos));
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

    bool protected_way[LLC_WAYS] = { false };
    for (uint32_t pos = 0; pos < 8; ++pos) {
        const uint32_t way = get_recent_way(set, pos);
        if (way < LLC_WAYS)
            protected_way[way] = true;
    }

    uint32_t victim = 0;
    uint32_t lowest_hazard = 256;
    const uint32_t start = tie_cursor[set] % LLC_WAYS;

    for (uint32_t step = 0; step < LLC_WAYS; ++step) {
        const uint32_t way = (start + step) % LLC_WAYS;
        if (protected_way[way])
            continue;

        const uint32_t hazard = estimate_hazard(set, get_line_meta(set, way));
        if (hazard < lowest_hazard) {
            lowest_hazard = hazard;
            victim = way;
        }
    }

    tie_cursor[set] = static_cast<uint8_t>((victim + 1) % LLC_WAYS);
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;
    (void)PC;
    (void)victim_addr;

    if (way >= LLC_WAYS)
        return;

    // Age every active exposure on each same-set demand reference.
    if (type == 0 || type == 1) {
        for (uint32_t other = 0; other < LLC_WAYS; ++other) {
            uint8_t meta = get_line_meta(set, other);
            if (meta != 0 && meta < 15)
                set_line_meta(set, other, static_cast<uint8_t>(meta + 1));
        }
    }

    uint8_t meta = hit ? get_line_meta(set, way) : 0;

    if (type == 3) { // A matching writeback hit supplies a delay sample.
        if (hit && meta != 0)
            increment_histogram(set, delay_bin(static_cast<uint32_t>(meta - 1)));
        // This writeback ends the active exposure interval.
        meta = 0;
    } else if (type == 1) {
        // An RFO begins a fresh interval, whether it hit or filled.
        meta = 1;
    } else if (!hit) {
        // A non-RFO fill starts a new line lifecycle without inherited evidence.
        meta = 0;
    }

    set_line_meta(set, way, meta);
    record_recent_way(set, way);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}