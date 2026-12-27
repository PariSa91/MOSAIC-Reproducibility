#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define META_BYTES 28673
#define SHCT_ENTRIES 16

// Seven bits per resident line: signature, reused flag, and RRPV.
static uint8_t replacement_meta[META_BYTES];
static uint8_t signature_counter[SHCT_ENTRIES];
// Low nibble: victim cursor. High three bits: per-set admission pressure.
static uint8_t set_state[LLC_SETS];

static uint8_t get_meta(uint32_t index)
{
    const uint32_t bitpos = index * 7;
    const uint32_t bytepos = bitpos >> 3;
    const uint32_t shift = bitpos & 7;
    const uint16_t packed = static_cast<uint16_t>(replacement_meta[bytepos]) |
                            (static_cast<uint16_t>(replacement_meta[bytepos + 1]) << 8);
    return static_cast<uint8_t>((packed >> shift) & 0x7f);
}

static void set_meta(uint32_t index, uint8_t value)
{
    const uint32_t bitpos = index * 7;
    const uint32_t bytepos = bitpos >> 3;
    const uint32_t shift = bitpos & 7;
    uint16_t packed = static_cast<uint16_t>(replacement_meta[bytepos]) |
                      (static_cast<uint16_t>(replacement_meta[bytepos + 1]) << 8);
    const uint16_t mask = static_cast<uint16_t>(0x7f << shift);
    packed = static_cast<uint16_t>((packed & static_cast<uint16_t>(~mask)) |
                                   (static_cast<uint16_t>(value & 0x7f) << shift));
    replacement_meta[bytepos] = static_cast<uint8_t>(packed & 0xff);
    replacement_meta[bytepos + 1] = static_cast<uint8_t>(packed >> 8);
}

static uint32_t pc_signature(uint64_t PC)
{
    uint64_t hash = PC >> 2;
    hash ^= hash >> 17;
    hash *= 0xed5ad4bbULL;
    hash ^= hash >> 11;
    hash *= 0xac4c1b51ULL;
    hash ^= hash >> 15;
    return static_cast<uint32_t>(hash % 15ULL); // 15 is reserved for writebacks.
}

static uint32_t admission_hash(uint64_t PC, uint64_t paddr)
{
    uint64_t hash = (paddr >> 6) ^ (PC >> 2);
    hash ^= hash >> 19;
    hash *= 0x9e3779b97f4a7c15ULL;
    hash ^= hash >> 23;
    return static_cast<uint32_t>(hash);
}

static uint32_t set_pressure(uint32_t set)
{
    return (set_state[set] >> 4) & 0x07;
}

static void adjust_pressure(uint32_t set, int delta)
{
    uint32_t level = set_pressure(set);
    if (delta > 0 && level < 7)
        ++level;
    else if (delta < 0 && level > 0)
        --level;
    set_state[set] = static_cast<uint8_t>((set_state[set] & 0x0f) | (level << 4));
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < META_BYTES; ++i)
        replacement_meta[i] = 0;

    for (uint32_t i = 0; i < SHCT_ENTRIES; ++i)
        signature_counter[i] = 1;

    for (uint32_t i = 0; i < LLC_SETS; ++i)
        set_state[i] = static_cast<uint8_t>(6 << 4);
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;

    if (set >= LLC_SETS)
        return 0;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    // Only low-confidence LOAD and PREFETCH fills can be bypassed.
    if (type == LOAD || type == PREFETCH) {
        const uint32_t signature = pc_signature(PC);
        if ((signature_counter[signature] & 0x03) == 0) {
            uint32_t threshold = set_pressure(set);
            if (type == PREFETCH && threshold < 7)
                ++threshold;
            if ((admission_hash(PC, paddr) & 7) < threshold)
                return 16;
        }
    }

    for (;;) {
        const uint32_t start = set_state[set] & 0x0f;
        uint32_t victim = LLC_WAYS;
        uint32_t best_writeback = 2;
        uint32_t best_reused = 2;
        uint32_t best_confidence = 4;
        uint32_t best_offset = LLC_WAYS;

        for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
            const uint32_t way = (start + offset) & (LLC_WAYS - 1);
            const uint8_t meta = get_meta(set * LLC_WAYS + way);
            if (((meta >> 5) & 0x03) != 3)
                continue;

            const uint32_t is_writeback = ((meta & 0x0f) == 15) ? 0 : 1;
            const uint32_t reused = (meta & 0x10) ? 1 : 0;
            const uint32_t confidence = is_writeback ? 0 :
                                        (signature_counter[meta & 0x0f] & 0x03);

            if (victim == LLC_WAYS ||
                is_writeback < best_writeback ||
                (is_writeback == best_writeback && reused < best_reused) ||
                (is_writeback == best_writeback && reused == best_reused &&
                 confidence < best_confidence) ||
                (is_writeback == best_writeback && reused == best_reused &&
                 confidence == best_confidence && offset < best_offset)) {
                victim = way;
                best_writeback = is_writeback;
                best_reused = reused;
                best_confidence = confidence;
                best_offset = offset;
            }
        }

        if (victim != LLC_WAYS) {
            set_state[set] = static_cast<uint8_t>((set_state[set] & 0xf0) |
                                                  ((victim + 1) & 0x0f));
            return victim;
        }

        // Age all residents until at least one reaches maximum RRPV.
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint32_t index = set * LLC_WAYS + way;
            uint8_t meta = get_meta(index);
            uint8_t rrpv = static_cast<uint8_t>((meta >> 5) & 0x03);
            if (rrpv < 3)
                ++rrpv;
            meta = static_cast<uint8_t>((meta & 0x1f) | (rrpv << 5));
            set_meta(index, meta);
        }
    }
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;

    // Bypassed allocations have no resident way metadata.
    if (set >= LLC_SETS || way >= LLC_WAYS)
        return;

    const uint32_t index = set * LLC_WAYS + way;
    uint8_t meta = get_meta(index);

    if (hit) {
        if ((meta & 0x10) == 0) {
            const uint32_t old_signature = meta & 0x0f;
            if (old_signature != 15) {
                uint8_t counter = signature_counter[old_signature] & 0x03;
                if (counter < 3)
                    signature_counter[old_signature] = static_cast<uint8_t>(counter + 1);
                adjust_pressure(set, -1);
            }
        }
        // Every hit resets recency; predictor feedback is recorded once per line.
        meta = static_cast<uint8_t>((meta & 0x0f) | 0x10);
        set_meta(index, meta);
        return;
    }

    // Unreused evictions train the signature counter and increase set selectivity.
    if (victim_addr != 0 && (meta & 0x10) == 0) {
        const uint32_t old_signature = meta & 0x0f;
        if (old_signature != 15) {
            uint8_t counter = signature_counter[old_signature] & 0x03;
            if (counter > 0)
                signature_counter[old_signature] = static_cast<uint8_t>(counter - 1);
            adjust_pressure(set, 1);
        }
    }

    uint32_t signature;
    uint8_t rrpv;
    if (type == WRITEBACK) {
        signature = 15;
        rrpv = 2;
    } else {
        signature = pc_signature(PC);
        const uint8_t confidence = signature_counter[signature] & 0x03;
        if (type == RFO)
            rrpv = (confidence >= 2) ? 0 : 2;
        else if (type == PREFETCH)
            rrpv = (confidence >= 2) ? 1 : 3;
        else
            rrpv = (confidence >= 2) ? 0 : ((confidence == 1) ? 2 : 3);
    }

    meta = static_cast<uint8_t>((signature & 0x0f) | (rrpv << 5));
    set_meta(index, meta);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}