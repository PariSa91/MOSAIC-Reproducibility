#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define META_BITS 7
#define META_BYTES ((LLC_SETS * LLC_WAYS * META_BITS) / 8)

// Each line stores a 5-bit signature and a 2-bit RRPV, packed continuously.
// Signature 31 is reserved to mark an uninitialized/invalid way.
static uint8_t line_meta[META_BYTES];
// Five-bit signature-indexed, 2-bit saturating reuse counters.
static uint8_t reuse_counter[32];
static uint16_t selector;

static uint8_t ReadMeta(uint32_t set, uint32_t way)
{
    const uint32_t bit = (set * LLC_WAYS + way) * META_BITS;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;
    uint16_t pair = line_meta[byte];
    if (byte + 1 < META_BYTES)
        pair |= static_cast<uint16_t>(line_meta[byte + 1]) << 8;
    return static_cast<uint8_t>((pair >> shift) & 0x7fu);
}

static void WriteMeta(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t bit = (set * LLC_WAYS + way) * META_BITS;
    const uint32_t byte = bit >> 3;
    const uint32_t shift = bit & 7u;
    uint16_t pair = line_meta[byte];
    if (byte + 1 < META_BYTES)
        pair |= static_cast<uint16_t>(line_meta[byte + 1]) << 8;
    const uint16_t mask = static_cast<uint16_t>(0x7fu << shift);
    pair = static_cast<uint16_t>((pair & ~mask) | ((static_cast<uint16_t>(value) << shift) & mask));
    line_meta[byte] = static_cast<uint8_t>(pair & 0xffu);
    if (byte + 1 < META_BYTES)
        line_meta[byte + 1] = static_cast<uint8_t>(pair >> 8);
}

static uint8_t Signature(uint64_t PC)
{
    uint64_t mixed = PC ^ (PC >> 7) ^ (PC >> 17) ^ (PC >> 31);
    uint8_t sig = static_cast<uint8_t>(mixed & 31u);
    return sig == 31u ? 30u : sig;
}

static bool IsShipLeader(uint32_t set)
{
    return (set & 63u) == 0u;
}

static bool IsSrripLeader(uint32_t set)
{
    return (set & 63u) == 1u;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set)
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            WriteMeta(set, way, static_cast<uint8_t>((31u << 2) | 3u));

    for (uint32_t i = 0; i < 32; ++i)
        reuse_counter[i] = 0;
    selector = 512;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;
    set %= LLC_SETS;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            if ((ReadMeta(set, way) & 3u) == 3u)
                return way;

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            uint8_t meta = ReadMeta(set, way);
            uint8_t rrpv = meta & 3u;
            if (rrpv < 3u)
                WriteMeta(set, way, static_cast<uint8_t>((meta & 0x7cu) | (rrpv + 1u)));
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
    (void)type;

    if (way >= LLC_WAYS)
        return;
    set %= LLC_SETS;

    if (hit) {
        uint8_t meta = ReadMeta(set, way);
        uint8_t sig = static_cast<uint8_t>(meta >> 2);
        if (sig < 31u) {
            uint8_t &counter = reuse_counter[sig];
            counter = (counter >= 2u) ? 3u : static_cast<uint8_t>(counter + 2u);
        }
        WriteMeta(set, way, static_cast<uint8_t>((meta & 0x7cu) | 0u));
        return;
    }

    if (IsShipLeader(set) && selector < 1023u)
        ++selector; // A SHiP-leader miss favors SRRIP in follower sets.
    else if (IsSrripLeader(set) && selector > 0u)
        --selector; // An SRRIP-leader miss favors SHiP in follower sets.

    uint8_t old_meta = ReadMeta(set, way);
    uint8_t old_sig = static_cast<uint8_t>(old_meta >> 2);
    if (old_sig < 31u && reuse_counter[old_sig] > 0u)
        --reuse_counter[old_sig];

    const uint8_t sig = Signature(PC);
    bool use_ship;
    if (IsShipLeader(set))
        use_ship = true;
    else if (IsSrripLeader(set))
        use_ship = false;
    else
        use_ship = selector > 512u;

    uint8_t insertion_rrpv;
    if (!use_ship)
        insertion_rrpv = 2u;
    else
        insertion_rrpv = (reuse_counter[sig] >= 2u) ? 0u : 3u;

    WriteMeta(set, way, static_cast<uint8_t>((sig << 2) | insertion_rrpv));
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}