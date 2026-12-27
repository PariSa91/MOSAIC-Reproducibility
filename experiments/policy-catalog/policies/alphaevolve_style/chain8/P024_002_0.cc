#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define META_BYTES 28673
#define SHCT_ENTRIES 16

// Seven bits per line: four-bit PC signature, one reuse bit, and two-bit RRPV.
static uint8_t replacement_meta[META_BYTES];
static uint8_t signature_counter[SHCT_ENTRIES];
static uint16_t policy_selector;
static uint32_t bip_counter;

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
    return static_cast<uint32_t>(hash) & 0x0f;
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < META_BYTES; i++)
        replacement_meta[i] = 0;
    for (uint32_t i = 0; i < SHCT_ENTRIES; i++)
        signature_counter[i] = 0;

    policy_selector = 512;
    bip_counter = 0;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    for (uint32_t way = 0; way < LLC_WAYS; way++)
        if (!current_set[way].valid)
            return way;

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; way++)
            if (((get_meta(set * LLC_WAYS + way) >> 5) & 0x3) == 3)
                return way;

        for (uint32_t way = 0; way < LLC_WAYS; way++) {
            const uint32_t index = set * LLC_WAYS + way;
            uint8_t meta = get_meta(index);
            uint8_t rrpv = static_cast<uint8_t>((meta >> 5) & 0x3);
            if (rrpv < 3)
                rrpv++;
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
    (void)type;

    // Sets 0 mod 16 are SHiP leaders; sets 1 mod 16 are BIP/LIP leaders.
    if ((set & 0x0f) == 0) {
        if (hit) {
            if (policy_selector < 1023)
                policy_selector++;
        } else if (policy_selector > 0) {
            policy_selector--;
        }
    } else if ((set & 0x0f) == 1) {
        if (hit) {
            if (policy_selector > 0)
                policy_selector--;
        } else if (policy_selector < 1023) {
            policy_selector++;
        }
    }

    if (way >= LLC_WAYS)
        return;

    const uint32_t index = set * LLC_WAYS + way;
    uint8_t meta = get_meta(index);

    if (hit) {
        // A hit marks reuse and promotes the line to RRPV zero.
        meta = static_cast<uint8_t>((meta | 0x10) & 0x9f);
        set_meta(index, meta);
        return;
    }

    // Learn from the departing line when this was not an empty-way fill.
    if (victim_addr != 0) {
        const uint32_t old_signature = meta & 0x0f;
        uint8_t counter = signature_counter[old_signature] & 0x03;
        if (meta & 0x10) {
            if (counter < 3)
                counter++;
        } else if (counter > 0) {
            counter--;
        }
        signature_counter[old_signature] = counter;
    }

    const uint32_t signature = pc_signature(PC);
    uint8_t rrpv = 3;

    // Leader sets use their fixed policy; follower sets use the learned choice.
    bool use_ship;
    if ((set & 0x0f) == 0)
        use_ship = true;
    else if ((set & 0x0f) == 1)
        use_ship = false;
    else
        use_ship = (policy_selector >= 512);

    if (use_ship) {
        if (signature_counter[signature] >= 2)
            rrpv = 0;
    } else {
        // Bimodal insertion: usually LIP, with occasional MRU insertion.
        bip_counter++;
        if ((bip_counter & 0x1f) == 0)
            rrpv = 0;
    }

    meta = static_cast<uint8_t>(signature | (rrpv << 5));
    set_meta(index, meta);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}