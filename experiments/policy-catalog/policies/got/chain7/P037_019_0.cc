#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048
#define LLC_WAYS 16
#define NUM_LINES (LLC_SETS * LLC_WAYS)
#define SIG_ENTRIES 256

// Two-bit RRPVs, packed four lines per byte (8 KiB).
static uint8_t rrpv[NUM_LINES / 4];
// Per-line signature and reuse/occupancy bits (about 9 KiB total).
static uint8_t line_signature[NUM_LINES];
static uint8_t line_reused[NUM_LINES / 8];
static uint8_t line_occupied[NUM_LINES / 8];
// Small saturating reuse predictor table.
static uint8_t signature_counter[SIG_ENTRIES];
static uint16_t psel;

static uint32_t LineIndex(uint32_t set, uint32_t way)
{
    return set * LLC_WAYS + way;
}

static uint8_t GetRRPV(uint32_t set, uint32_t way)
{
    const uint32_t index = LineIndex(set, way);
    const uint32_t shift = (index & 3u) * 2u;
    return (uint8_t)((rrpv[index >> 2] >> shift) & 3u);
}

static void SetRRPV(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t index = LineIndex(set, way);
    const uint32_t shift = (index & 3u) * 2u;
    const uint8_t mask = (uint8_t)(3u << shift);
    rrpv[index >> 2] = (uint8_t)((rrpv[index >> 2] & (uint8_t)~mask) |
                                 ((value & 3u) << shift));
}

static uint8_t GetBit(const uint8_t *bits, uint32_t index)
{
    return (uint8_t)((bits[index >> 3] >> (index & 7u)) & 1u);
}

static void SetBit(uint8_t *bits, uint32_t index, uint8_t value)
{
    const uint8_t mask = (uint8_t)(1u << (index & 7u));
    if (value)
        bits[index >> 3] |= mask;
    else
        bits[index >> 3] &= (uint8_t)~mask;
}

static uint8_t MakeSignature(uint64_t PC, uint64_t paddr)
{
    // Mix several PC fields; use the address as a fallback for PC-less traffic.
    uint64_t x = PC ? PC : (paddr >> 6);
    x ^= x >> 17;
    x ^= x >> 9;
    x ^= x >> 5;
    return (uint8_t)x;
}

static void TrainSignature(uint8_t signature, uint8_t reused)
{
    uint8_t &counter = signature_counter[signature];
    if (reused) {
        if (counter < 3)
            ++counter;
    } else if (counter > 0) {
        --counter;
    }
}

static uint8_t UseSHiP(uint32_t set)
{
    const uint32_t leader = set & 63u;
    if (leader == 0)
        return 0; // SRRIP leader
    if (leader == 1)
        return 1; // SHiP leader
    return (uint8_t)(psel >= 512);
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < NUM_LINES / 4; ++i)
        rrpv[i] = 0xff;
    for (uint32_t i = 0; i < NUM_LINES; ++i)
        line_signature[i] = 0;
    for (uint32_t i = 0; i < NUM_LINES / 8; ++i) {
        line_reused[i] = 0;
        line_occupied[i] = 0;
    }
    for (uint32_t i = 0; i < SIG_ENTRIES; ++i)
        signature_counter[i] = 1; // weakly predict no reuse
    psel = 512;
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

    // A replacement miss in an SRRIP leader favors SHiP, and vice versa.
    const uint32_t leader = set & 63u;
    if (leader == 0 && psel < 1023)
        ++psel;
    else if (leader == 1 && psel > 0)
        --psel;

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (current_set[way].valid && GetRRPV(set, way) == 3)
                return way;
        }
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (current_set[way].valid) {
                const uint8_t value = GetRRPV(set, way);
                if (value < 3)
                    SetRRPV(set, way, (uint8_t)(value + 1));
            }
        }
    }
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)victim_addr;

    if (way >= LLC_WAYS)
        return; // In particular, do not allocate metadata for a bypass.

    const uint32_t index = LineIndex(set, way);
    if (hit) {
        if (GetBit(line_occupied, index) && !GetBit(line_reused, index)) {
            TrainSignature(line_signature[index], 1);
            SetBit(line_reused, index, 1);
        }
        SetRRPV(set, way, 0);
        return;
    }

    // On a fill, train the signature of the line being displaced, if any.
    if (GetBit(line_occupied, index) && !GetBit(line_reused, index))
        TrainSignature(line_signature[index], 0);

    const uint8_t signature = MakeSignature(PC, paddr);
    line_signature[index] = signature;
    SetBit(line_reused, index, 0);
    SetBit(line_occupied, index, 1);

    uint8_t insertion;
    if (type == PREFETCH) {
        insertion = 3;
    } else if (UseSHiP(set)) {
        insertion = (signature_counter[signature] >= 2) ? 0 : 3;
    } else {
        insertion = 2; // SRRIP insertion
    }
    SetRRPV(set, way, insertion);
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}