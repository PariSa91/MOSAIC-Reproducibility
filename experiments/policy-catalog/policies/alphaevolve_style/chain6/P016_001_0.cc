#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define PC_TABLE_ENTRIES 4096

// Two-bit RRPV per line: 8 KiB total.
static uint32_t packed_rrpv[LLC_SETS][LLC_WAYS / 16];
// Two-bit saturating PC outcome counters: 1 KiB total.
static uint8_t pc_counters[PC_TABLE_ENTRIES / 4];
static uint32_t probe_counter;

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        for (uint32_t word = 0; word < LLC_WAYS / 16; ++word)
            packed_rrpv[set][word] = 0xFFFFFFFFu;

    for (uint32_t i = 0; i < PC_TABLE_ENTRIES / 4; ++i)
        pc_counters[i] = 0x55; // Neutral initial value (1) for each counter.

    probe_counter = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)paddr;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    uint64_t h = PC;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ULL;
    h ^= h >> 33;
    const uint32_t pc_index = static_cast<uint32_t>(h) & (PC_TABLE_ENTRIES - 1);
    const uint32_t counter_shift = (pc_index & 3) * 2;
    const uint32_t reuse_score = (pc_counters[pc_index >> 2] >> counter_shift) & 3;

    // Conservatively bypass low-confidence demand streams, but periodically
    // admit a probe so a changed access pattern can be learned.
    if ((type == 0 || type == 1) && reuse_score == 0) {
        ++probe_counter;
        if ((probe_counter & 15) != 0)
            return 16;
    }

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint32_t word = way / 16;
            const uint32_t shift = (way % 16) * 2;
            if (((packed_rrpv[set][word] >> shift) & 3) == 3)
                return way;
        }

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint32_t word = way / 16;
            const uint32_t shift = (way % 16) * 2;
            const uint32_t value = (packed_rrpv[set][word] >> shift) & 3;
            if (value < 3) {
                packed_rrpv[set][word] &= ~(3u << shift);
                packed_rrpv[set][word] |= (value + 1) << shift;
            }
        }
    }
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;
    (void)victim_addr;

    uint32_t old_score = 1;
    uint32_t pc_index = 0;
    uint32_t counter_shift = 0;
    const bool demand = (type == 0 || type == 1);

    if (demand) {
        uint64_t h = PC;
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdULL;
        h ^= h >> 33;
        h *= 0xc4ceb9fe1a85ec53ULL;
        h ^= h >> 33;
        pc_index = static_cast<uint32_t>(h) & (PC_TABLE_ENTRIES - 1);
        counter_shift = (pc_index & 3) * 2;
        old_score = (pc_counters[pc_index >> 2] >> counter_shift) & 3;

        uint32_t new_score = old_score;
        if (hit) {
            if (new_score < 3)
                ++new_score;
        } else if (new_score > 0) {
            --new_score;
        }
        pc_counters[pc_index >> 2] &= static_cast<uint8_t>(~(3u << counter_shift));
        pc_counters[pc_index >> 2] |= static_cast<uint8_t>(new_score << counter_shift);
    }

    // A bypass has no resident line state to update, but still trains the
    // demand predictor above using the miss outcome.
    if (set >= LLC_SETS || way >= LLC_WAYS)
        return;

    const uint32_t word = way / 16;
    const uint32_t shift = (way % 16) * 2;
    uint32_t new_rrpv;

    if (hit) {
        new_rrpv = 0;
    } else if (type == 0 || type == 1) {
        if (old_score >= 2)
            new_rrpv = 1;
        else if (old_score == 1)
            new_rrpv = 2;
        else
            new_rrpv = 3;
    } else {
        // Prefetches and writebacks enter with low retention priority.
        new_rrpv = 3;
    }

    packed_rrpv[set][word] &= ~(3u << shift);
    packed_rrpv[set][word] |= new_rrpv << shift;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}