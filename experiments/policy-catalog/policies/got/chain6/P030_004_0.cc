#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define LLC_LINES (LLC_SETS * LLC_WAYS)
#define LINE_META_BYTES ((LLC_LINES * 7) / 8)
#define INVALID_META 0x7fu

// Seven packed bits per line: 5-bit signature, reuse outcome, and age bit.
static uint8_t line_meta[LINE_META_BYTES];
// 31 two-bit saturating reuse counters, packed four per byte.
static uint8_t reuse_counters[8];

static uint32_t Slot(uint32_t set, uint32_t way)
{
    return set * LLC_WAYS + way;
}

static uint8_t GetLineMeta(uint32_t slot)
{
    const uint32_t first_bit = slot * 7;
    uint8_t value = 0;
    for (uint32_t bit = 0; bit < 7; ++bit) {
        const uint32_t pos = first_bit + bit;
        if ((line_meta[pos >> 3] >> (pos & 7)) & 1u)
            value |= static_cast<uint8_t>(1u << bit);
    }
    return value;
}

static void SetLineMeta(uint32_t slot, uint8_t value)
{
    const uint32_t first_bit = slot * 7;
    for (uint32_t bit = 0; bit < 7; ++bit) {
        const uint32_t pos = first_bit + bit;
        const uint8_t mask = static_cast<uint8_t>(1u << (pos & 7));
        if ((value >> bit) & 1u)
            line_meta[pos >> 3] |= mask;
        else
            line_meta[pos >> 3] &= static_cast<uint8_t>(~mask);
    }
}

static uint8_t GetCounter(uint32_t signature)
{
    const uint32_t shift = (signature & 3u) * 2;
    return static_cast<uint8_t>((reuse_counters[signature >> 2] >> shift) & 3u);
}

static void SetCounter(uint32_t signature, uint8_t value)
{
    const uint32_t shift = (signature & 3u) * 2;
    const uint8_t mask = static_cast<uint8_t>(3u << shift);
    reuse_counters[signature >> 2] = static_cast<uint8_t>(
        (reuse_counters[signature >> 2] & static_cast<uint8_t>(~mask)) |
        static_cast<uint8_t>((value & 3u) << shift));
}

static uint32_t MakeSignature(uint64_t PC)
{
    uint64_t folded = PC;
    folded ^= folded >> 11;
    folded ^= folded >> 23;
    folded ^= folded >> 37;
    // Signature 31 is reserved so the all-ones line encoding means invalid.
    return static_cast<uint32_t>(folded % 31u);
}

static void Train(uint32_t signature, bool reused)
{
    uint8_t counter = GetCounter(signature);
    if (reused) {
        if (counter < 3)
            ++counter;
    } else if (counter > 0) {
        --counter;
    }
    SetCounter(signature, counter);
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < LINE_META_BYTES; ++i)
        line_meta[i] = 0xff;
    for (uint32_t i = 0; i < 8; ++i)
        reuse_counters[i] = 0x55; // initialize all two-bit counters to weak-no-reuse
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

    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint8_t meta = GetLineMeta(Slot(set, way));
        if (meta == INVALID_META || (meta & 0x40u))
            return way;
    }

    // No line is old: age all residents, then choose the first one.
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        const uint32_t slot = Slot(set, way);
        const uint8_t meta = GetLineMeta(slot);
        SetLineMeta(slot, static_cast<uint8_t>(meta | 0x40u));
    }
    return 0;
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

    const uint32_t slot = Slot(set, way);
    uint8_t meta = GetLineMeta(slot);

    if (hit) {
        if (meta == INVALID_META) {
            const uint32_t signature = MakeSignature(PC);
            SetLineMeta(slot, static_cast<uint8_t>(signature | 0x20u));
        } else {
            // Record reuse for learning when this line is eventually displaced.
            SetLineMeta(slot, static_cast<uint8_t>((meta | 0x20u) & 0x3fu));
        }
        return;
    }

    // A fill displaces the prior resident; train its signature from its reuse bit.
    if (meta != INVALID_META) {
        const uint32_t old_signature = meta & 0x1fu;
        if (old_signature < 31)
            Train(old_signature, (meta & 0x20u) != 0);
    }

    const uint32_t signature = MakeSignature(PC);
    const bool predicts_reuse = GetCounter(signature) >= 2;
    // A predicted reusable line starts protected; otherwise it is immediately old.
    const uint8_t age = predicts_reuse ? 0u : 0x40u;
    SetLineMeta(slot, static_cast<uint8_t>(signature | age));
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}