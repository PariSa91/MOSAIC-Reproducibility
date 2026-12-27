#include "../inc/champsim_crc2.h"

#define LLC_SETS 2048U
#define LLC_WAYS 16U
#define NUM_LINES (LLC_SETS * LLC_WAYS)

// Two-bit RRPV per line: 8 KiB total.
static uint32_t rrpv_state[LLC_SETS];

// Five bits per line (four-bit signature plus reuse bit): 20 KiB total.
static uint8_t line_meta[(NUM_LINES * 5U + 7U) / 8U];

// Four-bit PC-signature predictor counters. Signature zero is reserved for
// lines which should not train the predictor.
static uint8_t reuse_counter[16];

// 10-bit saturating selectors. High values favor SRRIP for DRRIP and SHiP
// for the SHiP-versus-SRRIP comparison, respectively.
static uint32_t psel_drrip;
static uint32_t psel_ship;
static uint32_t random_state;

static uint32_t get_rrpv(uint32_t set, uint32_t way)
{
    return (rrpv_state[set] >> (2U * way)) & 3U;
}

static void set_rrpv(uint32_t set, uint32_t way, uint32_t value)
{
    const uint32_t shift = 2U * way;
    rrpv_state[set] = (rrpv_state[set] & ~(3U << shift)) |
                      ((value & 3U) << shift);
}

static uint8_t get_line_meta(uint32_t set, uint32_t way)
{
    const uint32_t bit_offset = (set * LLC_WAYS + way) * 5U;
    const uint32_t byte_offset = bit_offset >> 3U;
    const uint32_t shift = bit_offset & 7U;
    uint16_t word = line_meta[byte_offset];

    if (shift > 3U)
        word |= static_cast<uint16_t>(line_meta[byte_offset + 1U]) << 8U;

    return static_cast<uint8_t>((word >> shift) & 31U);
}

static void set_line_meta(uint32_t set, uint32_t way, uint8_t value)
{
    const uint32_t bit_offset = (set * LLC_WAYS + way) * 5U;
    const uint32_t byte_offset = bit_offset >> 3U;
    const uint32_t shift = bit_offset & 7U;
    const uint16_t mask = static_cast<uint16_t>(31U << shift);
    uint16_t word = line_meta[byte_offset];

    if (shift > 3U)
        word |= static_cast<uint16_t>(line_meta[byte_offset + 1U]) << 8U;

    word = static_cast<uint16_t>((word & ~mask) |
                                 ((static_cast<uint16_t>(value & 31U)) << shift));
    line_meta[byte_offset] = static_cast<uint8_t>(word & 0xFFU);

    if (shift > 3U)
        line_meta[byte_offset + 1U] = static_cast<uint8_t>(word >> 8U);
}

static uint32_t signature_for_pc(uint64_t PC)
{
    uint32_t sig = static_cast<uint32_t>((PC >> 2U) ^ (PC >> 7U) ^
                                         (PC >> 13U) ^ (PC >> 19U)) & 15U;
    return sig == 0U ? 1U : sig;
}

static void train_signature(uint32_t sig, bool reused)
{
    if (sig == 0U)
        return;

    if (reused) {
        if (reuse_counter[sig] < 3U)
            ++reuse_counter[sig];
    } else if (reuse_counter[sig] > 0U) {
        --reuse_counter[sig];
    }
}

// Four leaders of each kind per 128-set group.
// 1 = SRRIP, 2 = BRRIP, 3 = signature-guided insertion, 0 = follower.
static uint32_t leader_kind(uint32_t set)
{
    const uint32_t slot = set & 127U;
    if (slot < 4U)
        return 1U;
    if (slot < 8U)
        return 2U;
    if (slot < 12U)
        return 3U;
    return 0U;
}

static void saturating_increment(uint32_t *value)
{
    if (*value < 1023U)
        ++(*value);
}

static void saturating_decrement(uint32_t *value)
{
    if (*value > 0U)
        --(*value);
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < sizeof(line_meta); ++i)
        line_meta[i] = 0U;

    for (uint32_t set = 0; set < LLC_SETS; ++set)
        rrpv_state[set] = 0xFFFFFFFFU;

    for (uint32_t sig = 0; sig < 16U; ++sig)
        reuse_counter[sig] = 1U;

    psel_drrip = 512U;
    psel_ship = 512U;
    random_state = 0x9E3779B9U;
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set,
                        uint64_t PC, uint64_t paddr, uint32_t type)
{
    for (uint32_t way = 0; way < LLC_WAYS; ++way) {
        if (!current_set[way].valid)
            return way;
    }

    const uint32_t kind = leader_kind(set);

    // Train the sampled-set selectors on replacement events. A miss in a
    // policy's leader set moves its selector away from that policy.
    if (kind == 1U) {
        saturating_decrement(&psel_drrip);
        saturating_increment(&psel_ship);
    } else if (kind == 2U) {
        saturating_increment(&psel_drrip);
    } else if (kind == 3U) {
        saturating_decrement(&psel_ship);
    }

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (get_rrpv(set, way) == 3U) {
                // Train the evicted line's signature from its observed reuse.
                const uint8_t meta = get_line_meta(set, way);
                train_signature(meta & 15U, (meta & 16U) != 0U);
                return way;
            }
        }

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            const uint32_t value = get_rrpv(set, way);
            if (value < 3U)
                set_rrpv(set, way, value + 1U);
        }
    }
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    if (way >= LLC_WAYS)
        return;

    if (hit) {
        set_rrpv(set, way, 0U);

        // Only demand accesses count as evidence of future demand reuse.
        if (type == 0U || type == 1U) {
            uint8_t meta = get_line_meta(set, way);
            if ((meta & 15U) != 0U) {
                meta |= 16U;
                set_line_meta(set, way, meta);
            }
        }
        return;
    }

    const uint32_t kind = leader_kind(set);
    uint32_t policy = kind;
    if (policy == 0U) {
        if (psel_ship > 512U)
            policy = 3U;
        else
            policy = (psel_drrip >= 512U) ? 1U : 2U;
    }

    // Track demand-filled lines for signature learning; reserve signature zero
    // for prefetch and writeback fills, which do not train the predictor.
    uint32_t sig = 0U;
    if (type == 0U || type == 1U)
        sig = signature_for_pc(PC);
    set_line_meta(set, way, static_cast<uint8_t>(sig));

    if (type == 2U || type == 3U) {
        set_rrpv(set, way, 3U);
    } else if (policy == 1U) {
        // SRRIP insertion.
        set_rrpv(set, way, 2U);
    } else if (policy == 2U) {
        // BRRIP: mostly insert at distant priority, with occasional RRPV 2.
        random_state = random_state * 1664525U + 1013904223U;
        set_rrpv(set, way, ((random_state & 31U) == 0U) ? 2U : 3U);
    } else {
        // Signature-guided insertion: predicted-reuse lines receive a
        // second chance; predicted-cold lines enter at eviction priority.
        set_rrpv(set, way, (reuse_counter[sig] >= 2U) ? 2U : 3U);
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}