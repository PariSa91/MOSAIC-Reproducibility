#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define META_BYTES 28673
#define SHCT_ENTRIES 8
#define DEMAND_SIGNATURES 7

// Seven packed bits per line: 3-bit signature, reuse bit, and 3-bit RRPV.
// Total state: 28,673 + 8 + 2,048 bytes, within the 32 KiB budget.
static uint8_t replacement_meta[META_BYTES];
static uint8_t signature_counter[SHCT_ENTRIES];
static uint8_t victim_cursor[LLC_SETS];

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
    // Signature 7 is reserved for writeback lines.
    return static_cast<uint32_t>(hash % DEMAND_SIGNATURES);
}

static uint32_t admission_hash(uint64_t PC, uint64_t paddr)
{
    uint64_t hash = (paddr >> 6) ^ (PC >> 2);
    hash ^= hash >> 19;
    hash *= 0x9e3779b97f4a7c15ULL;
    hash ^= hash >> 23;
    return static_cast<uint32_t>(hash);
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < META_BYTES; i++)
        replacement_meta[i] = 0;

    for (uint32_t i = 0; i < SHCT_ENTRIES; i++)
        signature_counter[i] = 1;

    for (uint32_t i = 0; i < LLC_SETS; i++)
        victim_cursor[i] = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;

    if (set >= LLC_SETS)
        return 0;

    for (uint32_t way = 0; way < LLC_WAYS; way++)
        if (!current_set[way].valid)
            return way;

    if (type != WRITEBACK) {
        const uint32_t signature = pc_signature(PC);
        if (signature_counter[signature] == 0) {
            const uint32_t sample = admission_hash(PC, paddr);
            if (type == LOAD && (sample & 3) != 0)
                return 16;
            if (type == PREFETCH && (sample & 7) != 0)
                return 16;
        }
    }

    for (;;) {
        const uint32_t start = victim_cursor[set] & (LLC_WAYS - 1);
        for (uint32_t offset = 0; offset < LLC_WAYS; offset++) {
            const uint32_t way = (start + offset) & (LLC_WAYS - 1);
            const uint8_t meta = get_meta(set * LLC_WAYS + way);
            if (((meta >> 4) & 0x7) == 7) {
                victim_cursor[set] = static_cast<uint8_t>((way + 1) & (LLC_WAYS - 1));
                return way;
            }
        }

        for (uint32_t way = 0; way < LLC_WAYS; way++) {
            const uint32_t index = set * LLC_WAYS + way;
            uint8_t meta = get_meta(index);
            uint8_t rrpv = static_cast<uint8_t>((meta >> 4) & 0x7);
            if (rrpv < 7)
                rrpv++;
            meta = static_cast<uint8_t>((meta & 0x0f) | (rrpv << 4));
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

    // Way 16 indicates bypass; it has no resident metadata to update.
    if (set >= LLC_SETS || way >= LLC_WAYS)
        return;

    const uint32_t index = set * LLC_WAYS + way;
    uint8_t meta = get_meta(index);

    if (hit) {
        const uint32_t old_signature = meta & 0x07;
        if ((meta & 0x08) == 0 && old_signature != 7) {
            uint8_t counter = signature_counter[old_signature] & 0x03;
            if (counter < 3)
                counter++;
            signature_counter[old_signature] = counter;
        }
        meta = static_cast<uint8_t>((meta & 0x07) | 0x08);
        set_meta(index, meta); // Mark reused and reset RRPV to zero.
        return;
    }

    const uint32_t old_signature = meta & 0x07;
    if (victim_addr != 0 && (meta & 0x08) == 0 && old_signature != 7) {
        uint8_t counter = signature_counter[old_signature] & 0x03;
        if (counter > 0)
            counter--;
        signature_counter[old_signature] = counter;
    }

    uint32_t signature;
    uint8_t rrpv;
    if (type == WRITEBACK) {
        signature = 7;
        rrpv = 5;
    } else {
        signature = pc_signature(PC);
        const uint8_t confidence = signature_counter[signature] & 0x03;
        if (confidence >= 3)
            rrpv = 1;
        else if (confidence == 2)
            rrpv = 3;
        else if (confidence == 1)
            rrpv = 5;
        else
            rrpv = 7;
    }

    meta = static_cast<uint8_t>((signature & 0x07) | (rrpv << 4));
    set_meta(index, meta);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}