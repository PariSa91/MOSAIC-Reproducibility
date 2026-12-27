#include "../inc/champsim_crc2.h"

#include <cstdint>

#define LLC_SETS 2048
#define LLC_WAYS 16
#define PC_COUNTERS 4096

// Two bits per line: 2048 * 16 * 2 bits = 8 KiB.
static uint8_t rrip_state[(LLC_SETS * LLC_WAYS) / 4];
// Two bits per PC counter: 4096 * 2 bits = 1 KiB.
static uint8_t pc_reuse_state[PC_COUNTERS / 4];

void InitReplacementState()
{
    for (uint32_t i = 0; i < sizeof(rrip_state); ++i)
        rrip_state[i] = 0;

    // Weakly reuse-favorable initial state.
    for (uint32_t i = 0; i < PC_COUNTERS / 4; ++i)
        pc_reuse_state[i] = 0xAA; // counter value 2 in each 2-bit field
}

uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set, uint64_t PC, uint64_t paddr, uint32_t type)
{
    (void)cpu;
    (void)PC;
    (void)paddr;
    (void)type;

    for (uint32_t way = 0; way < LLC_WAYS; ++way)
        if (!current_set[way].valid)
            return way;

    for (;;) {
        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            uint32_t line = set * LLC_WAYS + way;
            uint32_t byte_index = line >> 2;
            uint32_t shift = (line & 3) * 2;
            uint32_t rrpv = (rrip_state[byte_index] >> shift) & 3;
            if (rrpv == 3)
                return way;
        }

        for (uint32_t way = 0; way < LLC_WAYS; ++way) {
            if (!current_set[way].valid)
                continue;
            uint32_t line = set * LLC_WAYS + way;
            uint32_t byte_index = line >> 2;
            uint32_t shift = (line & 3) * 2;
            uint32_t rrpv = (rrip_state[byte_index] >> shift) & 3;
            if (rrpv < 3) {
                ++rrpv;
                rrip_state[byte_index] = static_cast<uint8_t>(
                    (rrip_state[byte_index] & ~(3u << shift)) | (rrpv << shift));
            }
        }
    }
}

void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t victim_addr, uint32_t type, uint8_t hit)
{
    (void)cpu;
    (void)paddr;
    (void)victim_addr;

    // Way 16 represents a bypass. This policy does not bypass lines.
    if (way >= LLC_WAYS)
        return;

    uint64_t signature = PC >> 2;
    signature ^= signature >> 17;
    signature *= 0x9E3779B97F4A7C15ULL;
    signature ^= signature >> 29;
    uint32_t counter_index = static_cast<uint32_t>(signature) & (PC_COUNTERS - 1);
    uint32_t counter_byte = counter_index >> 2;
    uint32_t counter_shift = (counter_index & 3) * 2;
    uint32_t counter = (pc_reuse_state[counter_byte] >> counter_shift) & 3;

    uint32_t line = set * LLC_WAYS + way;
    uint32_t byte_index = line >> 2;
    uint32_t shift = (line & 3) * 2;

    if (hit) {
        // A hit makes this PC more likely to receive a favorable insertion position.
        if (counter < 3)
            ++counter;
        rrip_state[byte_index] = static_cast<uint8_t>(
            (rrip_state[byte_index] & ~(3u << shift)) | (0u << shift));
    } else {
        // Writebacks are retained at low priority and do not train the PC predictor.
        uint32_t insertion_rrpv = (type == WRITEBACK) ? 3 : ((counter >= 2) ? 2 : 3);
        rrip_state[byte_index] = static_cast<uint8_t>(
            (rrip_state[byte_index] & ~(3u << shift)) | (insertion_rrpv << shift));

        if (type != WRITEBACK && counter > 0)
            --counter;
    }

    if (type != WRITEBACK || hit) {
        pc_reuse_state[counter_byte] = static_cast<uint8_t>(
            (pc_reuse_state[counter_byte] & ~(3u << counter_shift)) | (counter << counter_shift));
    }
}

void PrintStats_Heartbeat()
{
}

void PrintStats()
{
}