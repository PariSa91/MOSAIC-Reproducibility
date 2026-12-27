#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define SIGNATURE_COUNT 1024

// Two-bit RRPV values, four ways packed per byte.
static uint8_t rrpv_bits[LLC_SETS][LLC_WAYS / 4];

// SHiP-like per-PC reuse predictor and per-line signature/reuse state.
static uint8_t signature_counter[SIGNATURE_COUNT];
static uint16_t line_signature[LLC_SETS][LLC_WAYS];
static uint8_t line_reused[LLC_SETS][LLC_WAYS];

// Policy IDs: 0 = SRRIP, 1 = BRRIP, 2 = SHiP-style insertion.
static uint32_t policy_misses[3];
static uint32_t random_state;
static uint8_t pending_valid[LLC_SETS];
static uint8_t pending_policy[LLC_SETS];
static int8_t pending_leader[LLC_SETS];

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3) * 2;
    return (rrpv_bits[set][way >> 2] >> shift) & 3;
}

static void SetRRPV(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t shift = (way & 3) * 2;
    uint8_t &cell = rrpv_bits[set][way >> 2];
    cell = (cell & ~(uint8_t)(3u << shift)) | ((value & 3u) << shift);
}

static uint32_t NextRandom(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static uint16_t GetSignature(uint64_t PC)
{
    uint64_t value = PC;
    value ^= value >> 17;
    value ^= value >> 9;
    value ^= value >> 5;
    return (uint16_t)(value & (SIGNATURE_COUNT - 1));
}

static uint32_t LeaderPolicy(uint32_t set)
{
    // Equal-sized leader groups, repeated across the LLC.
    switch (set & 63) {
        case 0:
        case 1: return 0;
        case 2:
        case 3: return 1;
        case 4:
        case 5: return 2;
        default: return 3; // Adaptive follower set.
    }
}

static uint32_t BestPolicy(void)
{
    // Favor SHiP on ties; otherwise choose the policy with fewer leader misses.
    uint32_t best = 2;
    for (uint32_t policy = 0; policy < 2; ++policy) {
        if (policy_misses[policy] < policy_misses[best])
            best = policy;
    }
    return best;
}

static uint32_t SelectPolicy(uint32_t set)
{
    const uint32_t leader = LeaderPolicy(set);
    return (leader < 3) ? leader : BestPolicy();
}

static void TrainSignature(uint16_t signature, uint8_t reused)
{
    uint8_t &counter = signature_counter[signature];
    if (reused) {
        if (counter < 7) ++counter;
    } else {
        if (counter > 0) --counter;
    }
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        pending_valid[set] = 0;
        pending_policy[set] = 2;
        pending_leader[set] = -1;
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            SetRRPV(set, way, 3);
            line_signature[set][way] = 0;
            line_reused[set][way] = 0;
        }
    }

    for (uint32_t i = 0; i < SIGNATURE_COUNT; ++i)
        signature_counter[i] = 1;

    policy_misses[0] = 0;
    policy_misses[1] = 0;
    policy_misses[2] = 0;
    random_state = 1;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    pending_valid[set] = 0;
    pending_leader[set] = -1;
    pending_policy[set] = (uint8_t)SelectPolicy(set);

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    pending_valid[set] = 1;
    const uint32_t leader = LeaderPolicy(set);
    if (leader < 3)
        pending_leader[set] = (int8_t)leader;

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (GetRRPV(set, way) == 3)
                return way;
        }
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            uint8_t value = GetRRPV(set, way);
            if (value < 3)
                SetRRPV(set, way, value + 1);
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

    if (way >= LLC_WAYS)
        return; // Includes a possible bypass notification.

    if (hit) {
        line_reused[set][way] = 1;
        SetRRPV(set, way, 0);
        return;
    }

    if (pending_valid[set]) {
        // Learn whether the evicted line's signature led to a reuse.
        TrainSignature(line_signature[set][way], line_reused[set][way]);

        if (pending_leader[set] >= 0) {
            const uint32_t leader = (uint32_t)pending_leader[set];
            ++policy_misses[leader];

            // Periodically decay scores so the choice can adapt over time.
            if (policy_misses[0] + policy_misses[1] + policy_misses[2] >= 32768) {
                policy_misses[0] >>= 1;
                policy_misses[1] >>= 1;
                policy_misses[2] >>= 1;
            }
        }
    }

    const uint32_t policy = pending_policy[set];
    uint8_t insertion_rrpv = 3;

    if (type == 2) {
        // Prefetch lines start distant and become more protected if reused.
        insertion_rrpv = 3;
    } else if (policy == 0) {
        insertion_rrpv = 2; // SRRIP
    } else if (policy == 1) {
        insertion_rrpv = ((NextRandom() & 31) == 0) ? 2 : 3; // BRRIP
    } else {
        const uint16_t signature = GetSignature(PC);
        insertion_rrpv = (signature_counter[signature] >= 4) ? 2 : 3;
    }

    line_signature[set][way] = GetSignature(PC);
    line_reused[set][way] = 0;
    SetRRPV(set, way, insertion_rrpv);
    pending_valid[set] = 0;
    pending_leader[set] = -1;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}