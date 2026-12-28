#include "pf_api.h"
#ifndef DEG
#define DEG 2
#endif
// per-page last offset and delta; on a repeated delta within the page, prefetch DEG steps ahead; on misses only if MISSONLY
namespace { struct E { uint64_t pg; int last, dl; bool v; }; E t[256]; }
void pf_init() { memset(t, 0, sizeof(t)); }
void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  uint64_t pg = addr >> 12; int off = (addr >> 6) & 63; E& e = t[pg % 256];
  if (!e.v || e.pg != pg) { e = {pg, off, 0, true}; return; }
  int d = off - e.last; if (!d) return;
  if (d == e.dl) for (int k = 1; k <= DEG; k++) { int o = off + d * k; if (o < 0 || o > 63) break; prefetch_line((pg << 12) | ((uint64_t)o << 6), 1); }
  e.dl = d; e.last = off; }
void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {}
