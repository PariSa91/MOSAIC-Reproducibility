#include "../inc/champsim_crc2.h"

#include <stdint.h>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define PAIR_BUCKETS 256
#define PAIR_ASSOC 4
#define PAIR_ENTRIES (PAIR_BUCKETS * PAIR_ASSOC)
#define FP_MASK 0x00ffffffULL

// Exactly 8 bytes per entry: the pair signature, affinity, local age,
// validity, and explicit padding.
struct PairEntry {
    uint32_t key;
    uint8_t score;
    uint8_t epoch;
    uint8_t valid;
    uint8_t pad;
};

static PairEntry pair_table[PAIR_ENTRIES];

// Per set: two sampled resident fingerprints (24 bits each), a 4-bit sample
// cursor, a 4-bit victim tie cursor, and a 4-bit writeback countdown.
static uint64_t set_history[LLC_SETS];

// Per set: demand-event clock [7:0], coalition price [11:8],
// writeback safety duration [15:12], and protected-way mask [31:16].
static uint32_t set_state[LLC_SETS];

static uint64_t mix64(uint64_t x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

static uint32_t line_fingerprint(uint64_t line_addr)
{
    uint32_t fp = (uint32_t)(mix64(line_addr) & FP_MASK);
    return fp == 0 ? 1U : fp;
}

static uint32_t pair_signature(uint32_t set, uint32_t a, uint32_t b)
{
    if (a > b) {
        const uint32_t tmp = a;
        a = b;
        b = tmp;
    }
    const uint64_t packed = ((uint64_t)set << 48) |
                         ((uint64_t)a << 24) | (uint64_t)b;
    uint32_t key = (uint32_t)mix64(packed);
    return key == 0 ? 1U : key;
}

static uint8_t effective_pair_score(const PairEntry *entry, uint8_t epoch)
{
    const uint8_t age = (uint8_t)(epoch - entry->epoch);
    if (age >= 128)
        return 0;
    const uint8_t shift = (uint8_t)(age / 16);
    if (shift >= 8)
        return 0;
    return (uint8_t)(entry->score >> shift);
}

static uint8_t lookup_pair(uint32_t set, uint32_t a, uint32_t b,
                           uint8_t epoch)
{
    if (a == 0 || b == 0 || a == b)
        return 0;

    const uint32_t key = pair_signature(set, a, b);
    const uint32_t bucket = (key ^ (key >> 16)) % PAIR_BUCKETS;
    const uint32_t base = bucket * PAIR_ASSOC;
    for (uint32_t i = 0; i < PAIR_ASSOC; ++i) {
        const PairEntry *entry = &pair_table[base + i];
        if (entry->valid && entry->key == key)
            return effective_pair_score(entry, epoch);
    }
    return 0;
}

static void strengthen_pair(uint32_t set, uint32_t a, uint32_t b,
                            uint8_t epoch)
{
    if (a == 0 || b == 0 || a == b)
        return;

    const uint32_t key = pair_signature(set, a, b);
    const uint32_t bucket = (key ^ (key >> 16)) % PAIR_BUCKETS;
    const uint32_t base = bucket * PAIR_ASSOC;
    uint32_t chosen = PAIR_ASSOC;
    uint8_t weakest = 255;
    uint8_t oldest = 0;

    for (uint32_t i = 0; i < PAIR_ASSOC; ++i) {
        PairEntry *entry = &pair_table[base + i];
        if (entry->valid && entry->key == key) {
            chosen = i;
            break;
        }
        if (!entry->valid) {
            chosen = i;
            break;
        }
        const uint8_t value = effective_pair_score(entry, epoch);
        const uint8_t age = (uint8_t)(epoch - entry->epoch);
        if (value < weakest || (value == weakest && age > oldest)) {
            weakest = value;
            oldest = age;
            chosen = i;
        }
    }

    PairEntry *entry = &pair_table[base + chosen];
    if (!entry->valid || entry->key != key) {
        entry->key = key;
        entry->score = 0;
        entry->epoch = epoch;
        entry->valid = 1;
        entry->pad = 0;
    } else {
        entry->score = effective_pair_score(entry, epoch);
        entry->epoch = epoch;
    }
    if (entry->score != 255)
        ++entry->score;
}

static uint32_t history_fp(uint64_t history, uint32_t slot)
{
    const uint32_t shift = slot == 0 ? 0 : 24;
    return (uint32_t)((history >> shift) & FP_MASK);
}

static uint64_t set_history_fp(uint64_t history, uint32_t slot, uint32_t fp)
{
    const uint32_t shift = slot == 0 ? 0 : 24;
    const uint64_t mask = FP_MASK << shift;
    return (history & ~mask) | (((uint64_t)fp & FP_MASK) << shift);
}

static uint32_t coalition_value(uint32_t set, uint32_t candidate,
                                const uint32_t *peers, uint32_t peer_count,
                                uint8_t epoch)
{
    uint32_t total = 0;
    for (uint32_t i = 0; i < peer_count; ++i)
        total += lookup_pair(set, candidate, peers[i], epoch);
    return total;
}

void InitReplacementState()
{
    for (uint32_t i = 0; i < PAIR_ENTRIES; ++i) {
        pair_table[i].key = 0;
        pair_table[i].score = 0;
        pair_table[i].epoch = 0;
        pair_table[i].valid = 0;
        pair_table[i].pad = 0;
    }
    for (uint32_t set = 0; set < LLC_SETS; ++set) {
        set_history[set] = 0;
        // Initial coalition price is 2; writeback marks last for 3
        // non-writeback events unless miss feedback shortens the duration.
        set_state[set] = (2U << 8) | (3U << 12);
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

    const uint32_t s = set % LLC_SETS;
    const uint32_t state = set_state[s];
    const uint8_t epoch = (uint8_t)(state & 0xffU);
    const uint8_t price = (uint8_t)((state >> 8) & 0x0fU);
    const uint16_t protected_mask = (uint16_t)(state >> 16);
    const uint64_t history = set_history[s];
    const uint8_t tie_cursor = (uint8_t)((history >> 52) & 0x0fU);

    bool has_unprotected = false;
    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if ((protected_mask & (uint16_t)(1U << way)) == 0)
            has_unprotected = true;

    uint32_t best_way = 0;
    uint32_t best_value = UINT32_MAX;
    for (uint32_t offset = 0; offset < LLC_WAYS; ++offset) {
        const uint32_t way = (tie_cursor + offset) & 0x0fU;
        if (has_unprotected &&
            (protected_mask & (uint16_t)(1U << way)) != 0)
            continue;

        const uint32_t candidate = line_fingerprint(current_set[way].full_addr >> 6);
        uint32_t value = 0;
        for (uint32_t peer_way = 0; peer_way < LLC_WAYS; ++peer_way) {
            if (peer_way == way)
                continue;
            const uint32_t peer = line_fingerprint(current_set[peer_way].full_addr >> 6);
            value += lookup_pair(s, candidate, peer, epoch);
        }
        // The adaptive local price makes any demonstrated coalition membership
        // more costly to evict when prior coalition-valued evictions were
        // followed by demand misses.
        if (value != 0)
            value += price;

        if (value < best_value) {
            best_value = value;
            best_way = way;
        }
    }

    const uint8_t next_cursor = (uint8_t)((tie_cursor + 1) & 0x0fU);
    set_history[s] = (history & ~(0x0fULL << 52)) |
                     ((uint64_t)next_cursor << 52);
    return best_way;
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way,
                            uint64_t paddr, uint64_t PC, uint64_t victim_addr,
                            uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)PC;

    const uint32_t s = set % LLC_SETS;
    uint32_t state = set_state[s];
    uint64_t history = set_history[s];
    uint16_t protected_mask = (uint16_t)(state >> 16);
    uint8_t remaining = (uint8_t)((history >> 56) & 0x0fU);
    uint8_t duration = (uint8_t)((state >> 12) & 0x0fU);
    uint8_t price = (uint8_t)((state >> 8) & 0x0fU);
    uint8_t epoch = (uint8_t)(state & 0xffU);

    const bool demand = (type == LOAD || type == RFO);
    const bool writeback = (type == WRITEBACK);

    if (!writeback && remaining != 0) {
        --remaining;
        if (remaining == 0)
            protected_mask = 0;
    }

    if (demand) {
        ++epoch;
        if (hit && (epoch & 0x1fU) == 0 && price != 0)
            --price;
    }

    // On a demand miss, increase the local coalition price when the displaced
    // line had measurable affinity to sampled resident demand-hit lines.
    if (demand && !hit && way < LLC_WAYS && victim_addr != 0) {
        const uint32_t victim_fp = line_fingerprint(victim_addr >> 6);
        uint32_t peers[2];
        uint32_t count = 0;
        for (uint32_t slot = 0; slot < 2; ++slot) {
            const uint32_t fp = history_fp(history, slot);
            if (fp != 0 && fp != victim_fp)
                peers[count++] = fp;
        }
        if (coalition_value(s, victim_fp, peers, count, epoch) != 0 && price < 15)
            ++price;
    }

    if (!hit && way < LLC_WAYS) {
        if (victim_addr != 0) {
            const uint32_t victim_fp = line_fingerprint(victim_addr >> 6);
            for (uint32_t slot = 0; slot < 2; ++slot)
                if (history_fp(history, slot) == victim_fp)
                    history = set_history_fp(history, slot, 0);
        }
        protected_mask &= (uint16_t)~(1U << way);
    }

    if (writeback) {
        if (hit) {
            if (way < LLC_WAYS && duration != 0) {
                protected_mask |= (uint16_t)(1U << way);
                remaining = duration;
            }
        } else {
            // A writeback miss is evidence that the short safety window is
            // too costly for this set; reduce it without erasing affinity.
            if (duration != 0)
                --duration;
            if (remaining > duration)
                remaining = duration;
            if (duration == 0 || remaining == 0)
                protected_mask = 0;
        }
    }

    if (demand && hit && way < LLC_WAYS) {
        const uint32_t accessed = line_fingerprint(paddr >> 6);
        uint32_t peers[2];
        uint32_t peer_count = 0;
        for (uint32_t slot = 0; slot < 2; ++slot) {
            const uint32_t fp = history_fp(history, slot);
            if (fp != 0 && fp != accessed)
                peers[peer_count++] = fp;
        }
        for (uint32_t i = 0; i < peer_count; ++i)
            strengthen_pair(s, accessed, peers[i], epoch);

        bool already_sampled = false;
        for (uint32_t slot = 0; slot < 2; ++slot)
            if (history_fp(history, slot) == accessed)
                already_sampled = true;
        if (!already_sampled) {
            uint8_t sample_cursor = (uint8_t)((history >> 48) & 0x0fU);
            const uint32_t slot = sample_cursor & 1U;
            history = set_history_fp(history, slot, accessed);
            sample_cursor = (uint8_t)((sample_cursor + 1) & 0x0fU);
            history = (history & ~(0x0fULL << 48)) |
                       ((uint64_t)sample_cursor << 48);
        }
    }

    history = (history & ~(0x0fULL << 56)) |
              ((uint64_t)(remaining & 0x0fU) << 56);
    state = (uint32_t)epoch |
            ((uint32_t)(price & 0x0fU) << 8) |
            ((uint32_t)(duration & 0x0fU) << 12) |
            ((uint32_t)protected_mask << 16);
    set_history[s] = history;
    set_state[s] = state;
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}