#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define NUM_LINES (LLC_SETS * LLC_WAYS)
#define PACKED_BYTES ((NUM_LINES * 6) / 8)

// Six bits per line: RRPV[1:0], frequency[4:2], and reused[5].
static uint8_t packed_state[PACKED_BYTES];
static uint8_t set_miss_age[LLC_SETS];
static uint16_t policy_selector;

static uint8_t GetLineState(uint32_t set, uint32_t way)
{
    const uint32_t index = set * LLC_WAYS + way;
    const uint32_t bit = index * 6;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;

    uint16_t chunk = packed_state[byte];
    if (shift + 6 > 8)
        chunk |= (uint16_t)packed_state[byte + 1] << 8;
    return (uint8_t)((chunk >> shift) & 0x3fu);
}

static void SetLineState(uint32_t set, uint32_t way, uint8_t state)
{
    const uint32_t index = set * LLC_WAYS + way;
    const uint32_t bit = index * 6;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;

    uint16_t chunk = packed_state[byte];
    if (shift + 6 > 8)
        chunk |= (uint16_t)packed_state[byte + 1] << 8;
    const uint16_t mask = (uint16_t)(0x3fu << shift);
    chunk = (uint16_t)((chunk & (uint16_t)~mask) |
                       (((uint16_t)state & 0x3fu) << shift));
    packed_state[byte] = (uint8_t)(chunk & 0xffu);
    if (shift + 6 > 8)
        packed_state[byte + 1] = (uint8_t)(chunk >> 8);
}

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    return (uint8_t)(GetLineState(set, way) & 3u);
}

static uint8_t GetFrequency(uint32_t set, uint32_t way)
{
    return (uint8_t)((GetLineState(set, way) >> 2) & 7u);
}

static uint8_t GetReused(uint32_t set, uint32_t way)
{
    return (uint8_t)((GetLineState(set, way) >> 5) & 1u);
}

static void SetFields(uint32_t set, uint32_t way, uint8_t rrpv,
                      uint8_t frequency, uint8_t reused)
{
    const uint8_t state = (uint8_t)((rrpv & 3u) |
                                    ((frequency & 7u) << 2) |
                                    ((reused & 1u) << 5));
    SetLineState(set, way, state);
}

static bool UseReuseConfidence(uint32_t set)
{
    const uint32_t leader = set & 63u;
    if (leader == 0)
        return false; // BRRIP leader
    if (leader == 1)
        return true;  // reuse-confidence leader
    return policy_selector > 512;
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < PACKED_BYTES; ++i)
        packed_state[i] = 0;
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        set_miss_age[set] = 0;
    policy_selector = 512;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    const uint32_t leader = set & 63u;
    if (leader == 0) {
        if (policy_selector < 1023)
            ++policy_selector;
    } else if (leader == 1) {
        if (policy_selector > 0)
            --policy_selector;
    }

    if (++set_miss_age[set] >= 32) {
        set_miss_age[set] = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            uint8_t state = GetLineState(set, way);
            uint8_t frequency = (uint8_t)((state >> 2) & 7u);
            if (frequency != 0) {
                --frequency;
                state = (uint8_t)((state & 0xe3u) | (frequency << 2));
                if (frequency == 0)
                    state &= 0xdfu; // discard stale reuse confidence
                SetLineState(set, way, state);
            }
        }
    }

    if (!UseReuseConfidence(set)) {
        // BRRIP victim selection: age all lines until one reaches RRPV 3.
        for (;;) {
            for (uint32_t way = 0; way < LLC_WAYS; ++way) {
                if (GetRRPV(set, way) == 3)
                    return way;
            }
            for (uint32_t way = 0; way < LLC_WAYS; ++way) {
                uint8_t state = GetLineState(set, way);
                uint8_t rrpv = (uint8_t)(state & 3u);
                if (rrpv < 3) {
                    state = (uint8_t)((state & 0xfcu) | (rrpv + 1));
                    SetLineState(set, way, state);
                }
            }
        }
    }

    // Prefer the least reuse-confident candidates, using RRPV to break ties.
    uint8_t min_score = 10;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint8_t frequency = GetFrequency(set, way);
        const uint8_t reused = GetReused(set, way);
        const uint8_t score = (uint8_t)(frequency + (reused ? 2 : 0));
        if (score < min_score)
            min_score = score;
    }

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint8_t frequency = GetFrequency(set, way);
            const uint8_t reused = GetReused(set, way);
            const uint8_t score = (uint8_t)(frequency + (reused ? 2 : 0));
            if (score == min_score && GetRRPV(set, way) == 3)
                return way;
        }
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint8_t frequency = GetFrequency(set, way);
            const uint8_t reused = GetReused(set, way);
            const uint8_t score = (uint8_t)(frequency + (reused ? 2 : 0));
            if (score == min_score) {
                uint8_t state = GetLineState(set, way);
                uint8_t rrpv = (uint8_t)(state & 3u);
                if (rrpv < 3) {
                    state = (uint8_t)((state & 0xfcu) | (rrpv + 1));
                    SetLineState(set, way, state);
                }
            }
        }
    }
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

    if (hit) {
        uint8_t frequency = GetFrequency(set, way);
        if (frequency < 7)
            ++frequency;
        SetFields(set, way, 0, frequency, 1);
        return;
    }

    const bool low_priority = (type == 2 || type == 3);
    const bool frequency_policy = UseReuseConfidence(set);
    uint8_t rrpv;

    if (low_priority) {
        rrpv = 3;
    } else if (frequency_policy) {
        rrpv = 2;
    } else {
        // BRRIP: mostly insert at distant re-reference, occasionally at 2.
        rrpv = (((paddr >> 6) & 31u) == 0) ? 2 : 3;
    }

    SetFields(set, way, rrpv, low_priority ? 0 : 1, 0);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}