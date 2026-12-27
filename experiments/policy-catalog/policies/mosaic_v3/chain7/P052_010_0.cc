#include "../inc/champsim_crc2.h"
#include <cstdint>
#include <cstring>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define LINE_COUNT (LLC_SETS * LLC_WAYS)

// Four fingerprint bits per way: 16 KiB total. The two per-set arrays
// add 4 KiB, keeping replacement metadata well below the 32 KiB budget.
static uint8_t successor_fingerprint[LINE_COUNT / 2];
static uint8_t last_accessed_way[LLC_SETS];
static uint8_t tie_start[LLC_SETS];

static uint8_t GetFingerprint(uint32_t index)
{
    const uint8_t packed = successor_fingerprint[index >> 1];
    return (index & 1) ? static_cast<uint8_t>(packed >> 4)
                       : static_cast<uint8_t>(packed & 0x0F);
}

static void SetFingerprint(uint32_t index, uint8_t value)
{
    uint8_t &packed = successor_fingerprint[index >> 1];
    value &= 0x0F;
    if (index & 1)
        packed = static_cast<uint8_t>((packed & 0x0F) | (value << 4));
    else
        packed = static_cast<uint8_t>((packed & 0xF0) | value);
}

// Hash the cache tag into one of the four fingerprint bits. For this cache,
// the tag corresponding to a physical address is paddr >> (6 + log2(2048)).
static uint32_t TagBucket(uint64_t tag)
{
    tag ^= tag >> 33;
    tag *= UINT64_C(0xff51afd7ed558ccd);
    tag ^= tag >> 33;
    tag *= UINT64_C(0xc4ceb9fe1a85ec53);
    tag ^= tag >> 33;
    return static_cast<uint32_t>(tag & 0x03);
}

void InitReplacementState()
{
    std::memset(successor_fingerprint, 0, sizeof(successor_fingerprint));
    std::memset(tie_start, 0, sizeof(tie_start));
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        last_accessed_way[set] = LLC_WAYS; // No predecessor observed yet.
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

    const uint32_t start = tie_start[set] & 0x0F;
    uint32_t victim = start;
    uint32_t least_support = LLC_WAYS;

    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t candidate = (start + offset) & 0x0F;
        const uint32_t bucket = TagBucket(
            static_cast<uint64_t>(current_set[candidate].tag));
        const uint8_t target_bit = static_cast<uint8_t>(1u << bucket);
        uint32_t incoming_support = 0;

        for (uint32_t source = 0; source < LLC_WAYS; ++source) {
            if (source == candidate)
                continue;
            const uint32_t index = set * LLC_WAYS + source;
            if (GetFingerprint(index) & target_bit)
                ++incoming_support;
        }

        // The cyclic scan makes the rotating pointer the tie-breaker.
        if (incoming_support < least_support) {
            least_support = incoming_support;
            victim = candidate;
        }
    }

    return victim;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;
    (void)victim_addr;
    (void)type;
    (void)hit;

    // A bypassed access has no resident way to serve as a predecessor.
    if (way >= LLC_WAYS) {
        last_accessed_way[set] = LLC_WAYS;
        return;
    }

    const uint32_t previous = last_accessed_way[set];
    if (previous < LLC_WAYS) {
        const uint32_t previous_index = set * LLC_WAYS + previous;
        const uint32_t bucket = TagBucket(paddr >> 17);
        SetFingerprint(previous_index,
                       static_cast<uint8_t>(GetFingerprint(previous_index) |
                                            (1u << bucket)));
    }

    // A fill installs a new line in this way, so it must not inherit the
    // displaced line's successor history.
    if (!hit)
        SetFingerprint(set * LLC_WAYS + way, 0);

    last_accessed_way[set] = static_cast<uint8_t>(way);
    if (!hit)
        tie_start[set] = static_cast<uint8_t>((way + 1) & 0x0F);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}