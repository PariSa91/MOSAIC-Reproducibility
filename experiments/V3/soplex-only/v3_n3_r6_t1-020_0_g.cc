// ===== MOSAIC V3 guard (set dueling against LRU, Qureshi et al. ISCA 2007) =====
// The searched policy below is compiled under renamed entry points. About 64 leader sets (1/32, chosen by a hash of the set index)
// always follow it, about 64 always follow LRU; a 12-bit saturating selector counts their miss difference and the other sets
// switch to the leader group that leads by a net 256 misses (hysteresis), starting with LRU. The searched policy sees every
// access in every set, so its predictors keep training; LRU state is kept for every set.
#define InitReplacementState mosaic_inner_Init
#define GetVictimInSet mosaic_inner_Victim
#define UpdateReplacementState mosaic_inner_Update
#define PrintStats_Heartbeat mosaic_inner_HB
#define PrintStats mosaic_inner_PS
// ----- searched policy -----
#include "../inc/champsim_crc2.h"

#include <stdint.h>
#include <limits.h>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define EDGE_COUNT 2

// Two packed rank words, two directed transition records, and a per-way
// writeback-hit-residency mask. Total: 16 bytes per set (32 KiB).
struct SetState {
    uint32_t ranks[2];
    uint8_t edge_source[EDGE_COUNT];
    uint8_t edge_destination[EDGE_COUNT];
    uint8_t edge_weights;
    uint8_t last_writeback_fp;
    uint16_t writeback_seen;
};

static SetState state[LLC_SETS];
static_assert(sizeof(SetState) * LLC_SETS <= 32 * 1024,
              "Replacement metadata exceeds 32 KiB");

static uint32_t get_rank(uint32_t set, uint32_t way)
{
    const uint32_t word = way >> 3;
    const uint32_t shift = (way & 7u) * 4u;
    return (state[set].ranks[word] >> shift) & 0xFu;
}

static void set_rank(uint32_t set, uint32_t way, uint32_t rank)
{
    const uint32_t word = way >> 3;
    const uint32_t shift = (way & 7u) * 4u;
    const uint32_t mask = 0xFu << shift;
    state[set].ranks[word] = (state[set].ranks[word] & ~mask) |
                             ((rank & 0xFu) << shift);
}

static uint32_t get_edge_weight(uint32_t set, uint32_t edge)
{
    return (state[set].edge_weights >> (edge * 4u)) & 0xFu;
}

static void set_edge_weight(uint32_t set, uint32_t edge, uint32_t weight)
{
    const uint32_t shift = edge * 4u;
    const uint32_t mask = 0xFu << shift;
    state[set].edge_weights = static_cast<uint8_t>(
        (state[set].edge_weights & ~mask) | ((weight & 0xFu) << shift));
}

static uint8_t fingerprint(uint64_t region)
{
    region ^= region >> 33;
    region *= 0xff51afd7ed558ccdULL;
    region ^= region >> 33;
    region *= 0xc4ceb9fe1a85ec53ULL;
    region ^= region >> 33;
    const uint8_t result = static_cast<uint8_t>(region);
    // Zero is reserved to mean that this set has no previous WB-hit tag.
    return result == 0 ? 1 : result;
}

static void update_recency(uint32_t set, uint32_t way)
{
    const uint32_t old_rank = get_rank(set, way);
    for (uint32_t other = 0; other < LLC_WAYS; ++other) {
        if (other == way)
            continue;
        const uint32_t rank = get_rank(set, other);
        if (rank < old_rank)
            set_rank(set, other, rank + 1);
    }
    set_rank(set, way, 0);
}

// A transition is useful only while it is being reinforced. Each WB-hit
// transition ages every nonmatching edge; a new observation starts at 1.
static void train_transition(uint32_t set, uint8_t source, uint8_t destination)
{
    int32_t matching_edge = -1;
    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        if (get_edge_weight(set, edge) != 0 &&
            state[set].edge_source[edge] == source &&
            state[set].edge_destination[edge] == destination) {
            matching_edge = static_cast<int32_t>(edge);
            break;
        }
    }

    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        if (static_cast<int32_t>(edge) == matching_edge)
            continue;
        const uint32_t weight = get_edge_weight(set, edge);
        if (weight != 0)
            set_edge_weight(set, edge, weight - 1);
    }

    if (matching_edge >= 0) {
        const uint32_t weight = get_edge_weight(set,
                                                static_cast<uint32_t>(matching_edge));
        if (weight < 15)
            set_edge_weight(set, static_cast<uint32_t>(matching_edge), weight + 1);
        return;
    }

    uint32_t target = EDGE_COUNT;
    uint32_t weakest = 16;
    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        const uint32_t weight = get_edge_weight(set, edge);
        if (weight == 0) {
            target = edge;
            break;
        }
        if (weight < weakest) {
            weakest = weight;
            target = edge;
        }
    }

    if (target < EDGE_COUNT) {
        state[set].edge_source[target] = source;
        state[set].edge_destination[target] = destination;
        set_edge_weight(set, target, 1);
    }
}

// Single-observation edges are treated as untrusted and do not influence
// victim selection until reinforced by a later matching WB-hit transition.
static uint32_t transition_cut_cost(uint32_t set, uint8_t resident_fp)
{
    uint32_t cost = 0;
    for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
        const uint32_t weight = get_edge_weight(set, edge);
        if (weight >= 2 &&
            (state[set].edge_source[edge] == resident_fp ||
             state[set].edge_destination[edge] == resident_fp))
            cost += weight;
    }
    return cost;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        state[set].ranks[0] = 0;
        state[set].ranks[1] = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            set_rank(set, way, way);
        state[set].edge_weights = 0;
        state[set].last_writeback_fp = 0;
        state[set].writeback_seen = 0;
        for (uint32_t edge = 0; edge < EDGE_COUNT; ++edge) {
            state[set].edge_source[edge] = 0;
            state[set].edge_destination[edge] = 0;
        }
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

    uint32_t best = LLC_WAYS;
    uint32_t best_cost = UINT32_MAX;
    uint32_t best_rank = 0;
    bool best_writeback_seen = true;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint32_t rank = get_rank(set, way);
        if (rank < 6)
            continue;

        const uint8_t resident_fp = fingerprint(current_set[way].tag);
        const uint32_t cost = transition_cut_cost(set, resident_fp);
        const bool writeback_seen =
            (state[set].writeback_seen & (static_cast<uint16_t>(1u) << way)) != 0;

        if (best == LLC_WAYS || cost < best_cost ||
            (cost == best_cost && writeback_seen < best_writeback_seen) ||
            (cost == best_cost && writeback_seen == best_writeback_seen &&
             rank > best_rank)) {
            best = way;
            best_cost = cost;
            best_rank = rank;
            best_writeback_seen = writeback_seen;
        }
    }

    return best < LLC_WAYS ? best : 0;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;

    if (way >= LLC_WAYS)
        return;

    update_recency(set, way);

    if (!hit)
        state[set].writeback_seen &=
            static_cast<uint16_t>(~(static_cast<uint16_t>(1u) << way));

    if (type != WRITEBACK || !hit)
        return;

    state[set].writeback_seen |= static_cast<uint16_t>(1u << way);
    const uint8_t current = fingerprint(paddr >> 17);
    if (state[set].last_writeback_fp != 0)
        train_transition(set, state[set].last_writeback_fp, current);
    state[set].last_writeback_fp = current;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}
// ----- end of searched policy -----
#undef InitReplacementState
#undef GetVictimInSet
#undef UpdateReplacementState
#undef PrintStats_Heartbeat
#undef PrintStats
void InitReplacementState();
uint32_t GetVictimInSet(uint32_t, uint32_t, const BLOCK *, uint64_t, uint64_t, uint32_t);
void UpdateReplacementState(uint32_t, uint32_t, uint32_t, uint64_t, uint64_t, uint64_t, uint32_t, uint8_t);
void PrintStats_Heartbeat();
void PrintStats();
static uint8_t mosaic_g_lru[2048][16];
static int mosaic_g_psel = 2048;        // 12-bit selector (0..4095), starts at the midpoint
static bool mosaic_g_mode = false;      // follower mode: false = LRU, true = searched policy (start: LRU)
// leader sets chosen by a multiplicative hash of the set index: about 64 policy leaders and 64 LRU leaders
static uint8_t mosaic_g_role(uint32_t s) { uint32_t h = (s * 2654435761u) >> 26; return h < 2 ? 1 : (h < 4 ? 2 : 0); } // 1: policy leader, 2: LRU leader
static bool mosaic_g_use_pol(uint32_t s) { uint8_t r = mosaic_g_role(s); return r == 1 || (r == 0 && mosaic_g_mode); }
void InitReplacementState() { for (int i = 0; i < 2048; i++) for (int j = 0; j < 16; j++) mosaic_g_lru[i][j] = j; mosaic_inner_Init(); }
uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *cs, uint64_t PC, uint64_t paddr, uint32_t type) {
    uint32_t v = mosaic_inner_Victim(cpu, set, cs, PC, paddr, type);
    uint8_t r = mosaic_g_role(set);
    if (r == 1 && mosaic_g_psel < 4095) mosaic_g_psel++;   // miss in a policy leader set: towards LRU
    if (r == 2 && mosaic_g_psel > 0) mosaic_g_psel--;      // miss in an LRU leader set: towards the policy
    // hysteresis: followers switch only after a net 256-miss advantage of one leader group, because every mode switch costs hits
    if (mosaic_g_psel <= 2048 - 256) mosaic_g_mode = true; else if (mosaic_g_psel >= 2048 + 256) mosaic_g_mode = false;
    if (mosaic_g_use_pol(set)) return v;
    for (uint32_t w = 0; w < 16; w++) if (!cs[w].valid) return w;
    for (uint32_t w = 0; w < 16; w++) if (mosaic_g_lru[set][w] == 15) return w;
    return 0;
}
void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t va, uint32_t type, uint8_t hit) {
    if (way < 16) { uint8_t o = mosaic_g_lru[set][way]; for (int i = 0; i < 16; i++) if (mosaic_g_lru[set][i] < o) mosaic_g_lru[set][i]++; mosaic_g_lru[set][way] = 0; }
    mosaic_inner_Update(cpu, set, way, paddr, PC, va, type, hit);
}
void PrintStats_Heartbeat() { mosaic_inner_HB(); }
void PrintStats() { mosaic_inner_PS(); }
