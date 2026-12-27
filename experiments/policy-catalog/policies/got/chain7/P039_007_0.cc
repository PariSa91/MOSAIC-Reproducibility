#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define GHOST_ENTRIES 256
#define SIGNATURE_CLASSES 14

// Packed 2-bit RRPV values: 8 KiB total.
static uint8_t rrpv[LLC_SETS][LLC_WAYS / 4];
// Packed 4-bit signatures: 16 KiB total. Signature 15 marks an invalid slot;
// signature 14 is reserved for untrained prefetch/writeback lines.
static uint8_t signature[LLC_SETS][LLC_WAYS / 2];
// One reuse bit per line: 4 KiB total.
static uint8_t reused[LLC_SETS][LLC_WAYS / 8];
// Fourteen 2-bit signature-history counters, packed into four bytes.
static uint8_t shct[4];
// Small direct-mapped ghost directory.
static uint64_t ghost_tag[GHOST_ENTRIES];
static uint8_t ghost_valid[GHOST_ENTRIES];

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    const uint32_t shift = (way & 3) * 2;
    return (rrpv[set][way >> 2] >> shift) & 3;
}

static void SetRRPV(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t shift = (way & 3) * 2;
    uint8_t &cell = rrpv[set][way >> 2];
    cell = (cell & (uint8_t)~(3u << shift)) | ((value & 3u) << shift);
}

static uint8_t GetSignature(uint32_t set, uint32_t way)
{
    const uint8_t cell = signature[set][way >> 1];
    return (way & 1) ? (cell >> 4) : (cell & 0x0f);
}

static void SetSignature(uint32_t set, uint32_t way, uint8_t value)
{
    uint8_t &cell = signature[set][way >> 1];
    if (way & 1)
        cell = (cell & 0x0f) | ((value & 0x0f) << 4);
    else
        cell = (cell & 0xf0) | (value & 0x0f);
}

static bool WasReused(uint32_t set, uint32_t way)
{
    return (reused[set][way >> 3] >> (way & 7)) & 1;
}

static void SetReused(uint32_t set, uint32_t way, bool value)
{
    uint8_t &cell = reused[set][way >> 3];
    const uint8_t mask = (uint8_t)(1u << (way & 7));
    if (value)
        cell |= mask;
    else
        cell &= (uint8_t)~mask;
}

static uint8_t GetCounter(uint8_t sig)
{
    const uint32_t shift = (sig & 3) * 2;
    return (shct[sig >> 2] >> shift) & 3;
}

static void SetCounter(uint8_t sig, uint8_t value)
{
    const uint32_t shift = (sig & 3) * 2;
    uint8_t &cell = shct[sig >> 2];
    cell = (cell & (uint8_t)~(3u << shift)) | ((value & 3u) << shift);
}

static uint8_t MakeSignature(uint64_t pc)
{
    pc >>= 2;
    pc ^= pc >> 17;
    pc ^= pc >> 9;
    pc *= 0x9e3779b97f4a7c15ULL;
    pc ^= pc >> 32;
    return (uint8_t)(pc % SIGNATURE_CLASSES);
}

static uint32_t GhostIndex(uint64_t block)
{
    block ^= block >> 17;
    block ^= block >> 31;
    block *= 0x9e3779b97f4a7c15ULL;
    return (uint32_t)(block >> 56) & (GHOST_ENTRIES - 1);
}

static bool TakeGhost(uint64_t block)
{
    const uint32_t index = GhostIndex(block);
    if (ghost_valid[index] && ghost_tag[index] == block) {
        ghost_valid[index] = 0;
        return true;
    }
    return false;
}

static void RememberEvicted(uint64_t block)
{
    const uint32_t index = GhostIndex(block);
    ghost_tag[index] = block;
    ghost_valid[index] = 1;
}

void InitReplacementState()
{
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        for (uint32_t i = 0; i < LLC_WAYS / 4; ++i)
            rrpv[set][i] = 0xff;
        for (uint32_t i = 0; i < LLC_WAYS / 2; ++i)
            signature[set][i] = 0xff;
        for (uint32_t i = 0; i < LLC_WAYS / 8; ++i)
            reused[set][i] = 0;
    }

    // Weakly predict no reuse until a signature demonstrates otherwise.
    for (uint32_t i = 0; i < 4; ++i)
        shct[i] = 0x55;

    for (uint32_t i = 0; i < GHOST_ENTRIES; ++i) {
        ghost_tag[i] = 0;
        ghost_valid[i] = 0;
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

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way)
            if (GetRRPV(set, way) == 3)
                return way;

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint8_t value = GetRRPV(set, way);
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

    // Bypassed accesses do not alter resident replacement metadata.
    if (way >= LLC_WAYS)
        return;

    if (hit) {
        uint8_t sig = GetSignature(set, way);
        if (sig == 14 && type != 2 && type != 3)
            SetSignature(set, way, MakeSignature(PC));
        SetReused(set, way, true);
        SetRRPV(set, way, 0);
        return;
    }

    const uint8_t old_sig = GetSignature(set, way);
    if (old_sig != 15) {
        if (old_sig < SIGNATURE_CLASSES) {
            uint8_t counter = GetCounter(old_sig);
            if (WasReused(set, way)) {
                if (counter < 3)
                    ++counter;
            } else if (counter > 0) {
                --counter;
            }
            SetCounter(old_sig, counter);
        }
        RememberEvicted(victim_addr >> 6);
    }

    const bool demand = (type == 0 || type == 1);
    const uint64_t block = paddr >> 6;
    const bool ghost_return = demand ? TakeGhost(block) : false;

    if (demand) {
        const uint8_t sig = MakeSignature(PC);
        const uint8_t insertion = GetCounter(sig) >= 2 ? 2 : 3;
        SetSignature(set, way, sig);
        SetReused(set, way, false);
        SetRRPV(set, way, ghost_return ? 0 : insertion);
    } else {
        SetSignature(set, way, 14);
        SetReused(set, way, false);
        SetRRPV(set, way, 3);
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}