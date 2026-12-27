#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16

// One byte per line: 2-bit RRPV and 3-bit hit frequency.
static uint8_t line_meta[LLC_SETS][LLC_WAYS];
static uint8_t set_miss_age[LLC_SETS];
static uint16_t policy_selector;

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    return (uint8_t)(line_meta[set][way] & 3u);
}

static void SetRRPV(uint32_t set, uint32_t way, uint8_t value)
{
    line_meta[set][way] = (uint8_t)((line_meta[set][way] & 0xfcu) | (value & 3u));
}

static uint8_t GetFrequency(uint32_t set, uint32_t way)
{
    return (uint8_t)((line_meta[set][way] >> 2) & 7u);
}

static void SetFrequency(uint32_t set, uint32_t way, uint8_t value)
{
    line_meta[set][way] = (uint8_t)((line_meta[set][way] & 0xe3u) | ((value & 7u) << 2));
}

static bool UseFrequencyPolicy(uint32_t set)
{
    const uint32_t leader = set & 63u;
    if (leader == 0)
        return false;
    if (leader == 1)
        return true;
    return policy_selector >= 512;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        set_miss_age[set] = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            line_meta[set][way] = 3u;
    }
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

    // Leader-set miss counts steer follower sets toward the lower-miss policy.
    const uint32_t leader = set & 63u;
    if (leader == 0) {
        if (policy_selector > 0)
            --policy_selector;
    } else if (leader == 1) {
        if (policy_selector < 1023)
            ++policy_selector;
    }

    // Slowly age frequency so old popularity does not dominate a new phase.
    if (++set_miss_age[set] >= 32) {
        set_miss_age[set] = 0;
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            uint8_t frequency = GetFrequency(set, way);
            if (frequency != 0)
                SetFrequency(set, way, (uint8_t)(frequency - 1));
        }
    }

    if (!UseFrequencyPolicy(set)) {
        for (;;) {
            for (uint32_t way = 0; way < LLC_WAYS; ++way) {
                if (GetRRPV(set, way) == 3)
                    return way;
            }
            for (uint32_t way = 0; way < LLC_WAYS; ++way) {
                const uint8_t rrpv = GetRRPV(set, way);
                if (rrpv < 3)
                    SetRRPV(set, way, (uint8_t)(rrpv + 1));
            }
        }
    }

    // Frequency policy: choose the least-hit lines, breaking ties by RRIP.
    uint8_t min_frequency = 7;
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint8_t frequency = GetFrequency(set, way);
        if (frequency < min_frequency)
            min_frequency = frequency;
    }
    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (GetFrequency(set, way) == min_frequency && GetRRPV(set, way) == 3)
                return way;
        }
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (GetFrequency(set, way) == min_frequency) {
                const uint8_t rrpv = GetRRPV(set, way);
                if (rrpv < 3)
                    SetRRPV(set, way, (uint8_t)(rrpv + 1));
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
    (void)PC;
    (void)victim_addr;

    if (way >= LLC_WAYS)
        return;

    if (hit) {
        uint8_t frequency = GetFrequency(set, way);
        if (frequency < 7)
            SetFrequency(set, way, (uint8_t)(frequency + 1));
        SetRRPV(set, way, 0);
        return;
    }

    const bool low_priority = (type == 2 || type == 3);
    SetRRPV(set, way, low_priority ? 3 : 2);
    SetFrequency(set, way, low_priority ? 0 : 1);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}