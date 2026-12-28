#include "pf_api.h"
#ifndef K
#define K 2
#endif
namespace { uint64_t s = 88172645463325252ull; }
void pf_init() {}
void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  uint64_t l = addr >> 6; for (int i = 0; i < K; i++) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; prefetch_line((((l >> 6) << 6) | (s & 63)) << 6, 1); } }
void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {}
