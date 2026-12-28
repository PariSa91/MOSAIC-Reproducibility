#include "pf_api.h"
// Next-line: on every load, prefetch the following cache line.
void pf_init() {}
void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  prefetch_line(((addr >> 6) + 1) << 6, 1);
}
void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {}
