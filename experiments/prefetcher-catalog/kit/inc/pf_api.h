// Interface between a generated L1D data prefetcher and the simulator (fast replay harness and ChampSim wrapper).
#ifndef PF_API_H
#define PF_API_H
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <array>
#include <vector>
// Provided by the simulator. pf_addr is a byte address. fill_l1 = 1 brings the line into the L1D,
// fill_l1 = 0 brings it only into the L2. Returns 1 if the request was accepted, 0 if the prefetch queue is full.
int prefetch_line(uint64_t pf_addr, int fill_l1);
// Defined by the prefetcher.
void pf_init();
void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type);
void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr);
#endif
