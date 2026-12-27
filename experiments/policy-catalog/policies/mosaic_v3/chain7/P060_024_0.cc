#include "../inc/champsim_crc2.h"
#include <cstdint>
#include <cstring>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define LINE_COUNT (LLC_SETS * LLC_WAYS)
#define LINE_SKETCH_BYTES ((LINE_COUNT * 6) / 8)

// Six packed bits per line (24 KiB): two transition-sketch bits,
// two hashed successor-way bits, and two link-state bits.
// One 32-bit state word per set (8 KiB); total metadata is 32 KiB.
static uint8_t line_records[LINE_SKETCH_BYTES];
static uint32_t set_state[LLC_SETS];

static uint8_t GetRecord(uint32_t index)
{
    const uint32_t bitpos = index * 6;
    const uint32_t bytepos = bitpos >> 3;
    const uint32_t shift = bitpos & 7;
    uint16_t value = line_records[bytepos];
    if (bytepos + 1 < LINE_SKETCH_BYTES)
        value |= static_cast<uint16_t>(line_records[bytepos + 1]) << 8;
    return static_cast<uint8_t>((value >> shift) & 0x3F);
}

static void SetRecord(uint32_t index, uint8_t record)
{
    const uint32_t bitpos = index * 6;
    const uint32_t bytepos = bitpos >> 3;
    const uint32_t shift = bitpos & 7;
    uint16_t value = line_records[bytepos];
    if (bytepos + 1 < LINE_SKETCH_BYTES)
        value |= static_cast<uint16_t>(line_records[bytepos + 1]) << 8;

    const uint16_t mask = static_cast<uint16_t>(0x3F) << shift;
    value = static_cast<uint16_t>((value & ~mask) |
        ((static_cast<uint16_t>(record) << shift) & mask));
    line_records[bytepos] = static_cast<uint8_t>(value & 0xFF);
    if (bytepos + 1 < LINE_SKETCH_BYTES)
        line_records[bytepos + 1] = static_cast<uint8_t>(value >> 8);
}

static uint32_t TransitionBucket(uint32_t previous_type, uint32_t type)
{
    // Fold directed access-type transitions into two compact classes.
    return (previous_type * 5 + type * 3 + (previous_type ^ type)) & 1;
}

void InitReplacementState()
{
    std::memset(line_records, 0, sizeof(line_records));
    std::memset(set_state, 0, sizeof(set_state));
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        // State fields: active mask [1:0], prior hit type [3:2],
        // prior bucket [5:4], access counter [9:6], prior way [13:10],
        // prior-valid [14], tie pointer [18:15], decay cursor [19].
        set_state[set] = (2u << 4) | ((set & 0x0F) << 15);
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

    const uint32_t state = set_state[set];
    const uint32_t active = state & 0x03;
    const uint32_t tie_start = (state >> 15) & 0x0F;

    uint32_t victim = tie_start;
    uint32_t best_link_loss = LLC_WAYS + 1;
    uint32_t best_coverage = 3;

    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (tie_start + offset) & 0x0F;
        const uint32_t candidate_hash = way & 0x03;
        uint32_t lost_links = 0;

        // A confirmed outgoing or incoming hashed link is lost if this way
        // is removed. Count each source record at most once.
        for (uint32_t source = 0; source < LLC_WAYS; ++source) {
            const uint8_t record = GetRecord(set * LLC_WAYS + source);
            const uint32_t sketch = record & 0x03;
            const uint32_t successor_hash = (record >> 2) & 0x03;
            const uint32_t status = (record >> 4) & 0x03;
            uint32_t link_bucket = 2;
            if (sketch == 1)
                link_bucket = 0;
            else if (sketch == 2)
                link_bucket = 1;

            if (status == 2 && link_bucket < 2 &&
                (active & (1u << link_bucket)) &&
                (source == way || successor_hash == candidate_hash))
                ++lost_links;
        }

        const uint8_t record = GetRecord(set * LLC_WAYS + way);
        const uint32_t sketch = record & 0x03;
        uint32_t coverage = 0;
        if (sketch == 1 && (active & 0x01))
            coverage = 1;
        else if (sketch == 2 && (active & 0x02))
            coverage = 1;

        if (lost_links < best_link_loss ||
            (lost_links == best_link_loss && coverage < best_coverage)) {
            best_link_loss = lost_links;
            best_coverage = coverage;
            victim = way;
        }
    }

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
    if (type > 3)
        type = 0;

    uint32_t state = set_state[set];
    uint32_t active = state & 0x03;
    uint32_t previous_type = (state >> 2) & 0x03;
    uint32_t last_bucket = (state >> 4) & 0x03;
    uint32_t access_count = (state >> 6) & 0x0F;
    uint32_t previous_way = (state >> 10) & 0x0F;
    uint32_t previous_valid = (state >> 14) & 0x01;
    uint32_t tie_start = (state >> 15) & 0x0F;
    uint32_t decay_cursor = (state >> 19) & 0x01;

    if (hit) {
        const uint32_t transition_source = previous_valid ? previous_type : type;
        const uint32_t bucket = TransitionBucket(transition_source, type);
        const uint8_t class_code = static_cast<uint8_t>(1u << bucket);
        const uint32_t line_index = set * LLC_WAYS + way;

        if (last_bucket == bucket)
            active |= (1u << bucket);

        // Keep the most recently observed transition class on this line.
        // A class change invalidates its old successor association.
        uint8_t record = GetRecord(line_index);
        if ((record & 0x03) != class_code)
            record = class_code;
        SetRecord(line_index, record);

        // Record the hit-to-hit within-set successor relationship on the
        // predecessor line. A repeated matching candidate is confirmed only
        // when its transition class is active.
        if (previous_valid) {
            const uint32_t predecessor_index = set * LLC_WAYS + previous_way;
            uint8_t predecessor = GetRecord(predecessor_index);
            const uint32_t old_sketch = predecessor & 0x03;
            const uint32_t old_successor = (predecessor >> 2) & 0x03;
            const uint32_t old_status = (predecessor >> 4) & 0x03;
            const uint32_t successor_hash = way & 0x03;
            uint32_t new_status = 1; // first observation: candidate

            if (old_sketch == class_code && old_successor == successor_hash &&
                (old_status == 1 || old_status == 2)) {
                new_status = (active & (1u << bucket)) ? 2 : old_status;
            }

            predecessor = static_cast<uint8_t>(class_code |
                (successor_hash << 2) | (new_status << 4));
            SetRecord(predecessor_index, predecessor);
        }

        previous_type = type;
        previous_way = way;
        previous_valid = 1;
        last_bucket = bucket;
    } else {
        // A fill starts a fresh line history and breaks adjacent-hit links.
        SetRecord(set * LLC_WAYS + way, 0);
        const uint32_t removed_hash = way & 0x03;
        for (uint32_t w = 0; w < LLC_WAYS; ++w) {
            if (w == way)
                continue;
            const uint32_t index = set * LLC_WAYS + w;
            uint8_t record = GetRecord(index);
            const uint32_t status = (record >> 4) & 0x03;
            const uint32_t successor_hash = (record >> 2) & 0x03;
            if (status != 0 && successor_hash == removed_hash)
                SetRecord(index, static_cast<uint8_t>(record & 0x0F));
        }
        previous_type = type;
        previous_valid = 0;
        last_bucket = 2; // no consecutive successful-hit transition
        tie_start = (way + 1) & 0x0F;
    }

    access_count = (access_count + 1) & 0x0F;
    if (access_count == 0) {
        const uint32_t decay_bucket = decay_cursor;
        active &= ~(1u << decay_bucket);
        const uint8_t aged_class = static_cast<uint8_t>(1u << decay_bucket);
        for (uint32_t w = 0; w < LLC_WAYS; ++w) {
            const uint32_t index = set * LLC_WAYS + w;
            const uint8_t record = GetRecord(index);
            if ((record & 0x03) == aged_class)
                SetRecord(index, 0);
        }
        decay_cursor ^= 1;
    }

    state = active |
            (previous_type << 2) |
            (last_bucket << 4) |
            (access_count << 6) |
            (previous_way << 10) |
            (previous_valid << 14) |
            (tie_start << 15) |
            (decay_cursor << 19);
    set_state[set] = state;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}