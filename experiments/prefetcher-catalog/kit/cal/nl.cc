#include "pf_api.h"
#ifndef N
#define N 1
#endif
#ifndef D0
#define D0 1
#endif
void pf_init() {}
void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  uint64_t l = addr >> 6; for (int i = 0; i < N; i++) { uint64_t p = l + D0 + i; if ((p >> 6) == (l >> 6)) prefetch_line(p << 6, 1); } }
void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {}
