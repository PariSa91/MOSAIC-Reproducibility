// Replays one fixed LLC access stream through a policy and writes one hit/miss byte per demand access.
// Used for behavioural similarity: two policies that keep the same lines produce the same bytes,
// whatever their code, names or comments look like.
#include "inc/champsim_crc2.h"
#include <vector>
#include <cstring>
#include <cstdlib>
struct Rec { uint64_t pc, paddr; uint32_t type, pad; };
static uint64_t ncyc = 0;
uint64_t get_cycle_count() { return ncyc * 20; }
uint64_t get_instr_count(uint32_t) { return ncyc * 10; }
uint64_t get_config_number() { return 1; }
static BLOCK blk[2048][16];
int main(int argc, char **argv) {
    FILE *f = fopen(argv[1], "rb"), *o = fopen(argv[2], "wb");
    InitReplacementState();
    Rec r; std::vector<uint8_t> out; long n=0,skip=argc>3?atol(argv[3]):0,ta=0,th=0,da=0,dh=0;
    while (fread(&r, sizeof r, 1, f) == 1) {
        ncyc++;
        uint64_t line = r.paddr >> 6; uint32_t set = line & 2047, way = 16; bool hit = false;
        for (uint32_t w = 0; w < 16; w++) if (blk[set][w].valid && blk[set][w].address == line) { way = w; hit = true; break; }
        uint64_t vaddr = 0;
        if (!hit) {
            way = GetVictimInSet(0, set, blk[set], r.pc, r.paddr, r.type);
            if (way > 16) return 3; if (way == 16 && r.type == WRITEBACK) { printf("\nWBBYPASS\n"); fflush(stdout); _Exit(4); }
            if (way < 16) {
                vaddr = blk[set][way].full_addr;
                BLOCK &b = blk[set][way]; b.valid = true; b.dirty = r.type == WRITEBACK;
                b.address = line; b.tag = line; b.full_addr = r.paddr;
            }
        } else if (r.type == WRITEBACK) blk[set][way].dirty = true;
        UpdateReplacementState(0, set, way, r.paddr, r.pc, vaddr, r.type, hit);
        if (r.type != WRITEBACK) out.push_back(hit);
        if (++n > skip) { ta++; th += hit; if (r.type != WRITEBACK) { da++; dh += hit; } }
    }
    fwrite(out.data(), 1, out.size(), o); fclose(o); printf("\nREPLAY %ld %ld %ld %ld\n", ta, th, da, dh); fflush(stdout); _Exit(0);
}
