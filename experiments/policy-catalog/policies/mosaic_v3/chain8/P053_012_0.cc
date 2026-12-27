#include "../inc/champsim_crc2.h"

#define NUM_CORE 1
#define LLC_SETS (NUM_CORE * 2048)
#define LLC_WAYS 16

// Metadata: 2-bit support per way, one 64-bit recent-access record per set,
// and 7 tree-PLRU bits per set. Total is below the 32 KiB budget.
static uint8_t support_state[LLC_SETS][LLC_WAYS / 4];
static uint64_t recent_line[LLC_SETS];
static uint8_t tree_state[LLC_SETS];
static uint32_t accesses_since_decay;

static uint32_t line_tag(uint64_t line_number)
{
    return (uint32_t)((line_number >> 11) & 0xffffffffu);
}

static uint32_t pc_signature(uint64_t pc)
{
    uint64_t x = pc;
    x ^= x >> 17;
    x *= 0xed5ad4bbULL;
    x ^= x >> 11;
    x *= 0xac4c1b51ULL;
    x ^= x >> 15;
    return (uint32_t)(x & 0x000fffffu);
}

// Record: tag[31:0], way[35:32], PC fingerprint[55:36], hit[56], valid[57].
static uint64_t make_record(uint32_t tag, uint32_t way,
                            uint32_t pc_sig, uint32_t hit)
{
    return (uint64_t)tag |
           ((uint64_t)(way & 0x0fu) << 32) |
           ((uint64_t)(pc_sig & 0x000fffffu) << 36) |
           ((uint64_t)(hit & 1u) << 56) |
           (1ULL << 57);
}

static uint32_t get_support(uint32_t set, uint32_t way)
{
    return (support_state[set][way >> 2] >> ((way & 3u) * 2u)) & 3u;
}

static void set_support(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t shift = (way & 3u) * 2u;
    const uint8_t mask = (uint8_t)(3u << shift);
    support_state[set][way >> 2] =
        (uint8_t)((support_state[set][way >> 2] & (uint8_t)~mask) |
                  ((value & 3u) << shift));
}

static void add_adjacency_support(uint32_t set, uint32_t way)
{
    const uint32_t value = get_support(set, way);
    if (value < 2)
        set_support(set, way, value + 1);
}

static void decay_support(void)
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint32_t value = get_support(set, way);
            if (value != 0)
                set_support(set, way, value - 1);
        }
    }
}

static void update_tree(uint32_t set, uint32_t way)
{
    uint32_t node = 1;
    for (uint32_t depth = 0; depth < 4; ++depth) {
        const uint32_t branch = (way >> (3u - depth)) & 1u;
        const uint8_t mask = (uint8_t)(1u << node);
        if (branch == 0)
            tree_state[set] |= mask;       // point replacement toward sibling
        else
            tree_state[set] &= (uint8_t)~mask;
        node = node * 2u + branch;
    }
}

static void tree_order(uint32_t set, uint32_t node, uint32_t depth,
                       uint32_t base, uint32_t order[LLC_WAYS],
                       uint32_t *position)
{
    if (depth == 4) {
        order[(*position)++] = base;
        return;
    }

    const uint32_t half = 1u << (3u - depth);
    const uint32_t first = (tree_state[set] >> node) & 1u;
    const uint32_t first_base = base + first * half;
    const uint32_t second_base = base + (1u - first) * half;
    tree_order(set, node * 2u + first, depth + 1u, first_base,
               order, position);
    tree_order(set, node * 2u + (1u - first), depth + 1u, second_base,
               order, position);
}

static bool record_matches(uint64_t record, uint32_t tag, uint32_t pc_sig)
{
    return ((record >> 57) & 1ULL) != 0 &&
           (uint32_t)record == tag &&
           (uint32_t)((record >> 36) & 0x000fffffu) == pc_sig &&
           ((record >> 56) & 1ULL) != 0;
}

void InitReplacementState()
{
    accesses_since_decay = 0;
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        recent_line[set] = 0;
        tree_state[set] = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            set_support(set, way, 0);
    }
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    uint32_t order[LLC_WAYS];
    uint32_t position = 0;
    tree_order(set, 1, 0, 0, order, &position);

    uint32_t victim = order[0];
    uint32_t lowest_support = get_support(set, victim);
    // The tree order is oldest-first and breaks equal-support ties.
    for (uint32_t i = 1; i < LLC_WAYS; ++i) {
        const uint32_t way = order[i];
        const uint32_t value = get_support(set, way);
        if (value < lowest_support) {
            victim = way;
            lowest_support = value;
        }
    }
    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    ++accesses_since_decay;
    if (accesses_since_decay >= LLC_SETS * 16u) {
        decay_support();
        accesses_since_decay = 0;
    }

    // Bypasses have no resident way to update.
    if (way >= LLC_WAYS)
        return;

    update_tree(set, way);

    const uint64_t line_number = paddr >> 6;
    const uint32_t key = line_tag(line_number);

    if (!hit) {
        const uint32_t victim_key = line_tag(victim_addr >> 6);
        const uint64_t old_record = recent_line[set];
        if (((old_record >> 57) & 1ULL) != 0 &&
            (uint32_t)old_record == victim_key &&
            ((old_record >> 32) & 0x0fu) == way)
            recent_line[set] = 0;
        set_support(set, way, 0);
    } else if (type == WRITEBACK) {
        // Recent writeback hits receive the top, decaying confidence level.
        set_support(set, way, 3);
    }

    if (type != LOAD && type != RFO)
        return;

    const uint32_t current_pc = pc_signature(PC);
    bool co_hit_neighbor = false;

    if (hit && line_number != 0) {
        const uint64_t neighbor = line_number - 1;
        const uint32_t neighbor_set = (uint32_t)(neighbor % LLC_SETS);
        const uint64_t record = recent_line[neighbor_set];
        if (record_matches(record, line_tag(neighbor), current_pc)) {
            add_adjacency_support(neighbor_set,
                                  (uint32_t)((record >> 32) & 0x0fu));
            co_hit_neighbor = true;
        }
    }

    if (hit && line_number != UINT64_MAX) {
        const uint64_t neighbor = line_number + 1;
        const uint32_t neighbor_set = (uint32_t)(neighbor % LLC_SETS);
        const uint64_t record = recent_line[neighbor_set];
        if (record_matches(record, line_tag(neighbor), current_pc)) {
            add_adjacency_support(neighbor_set,
                                  (uint32_t)((record >> 32) & 0x0fu));
            co_hit_neighbor = true;
        }
    }

    if (co_hit_neighbor)
        add_adjacency_support(set, way);

    recent_line[set] = make_record(key, way, current_pc, hit ? 1u : 0u);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}