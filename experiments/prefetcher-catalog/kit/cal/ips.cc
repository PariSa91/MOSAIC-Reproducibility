#include "pf_api.h"
#ifndef DEG
#define DEG 3
#endif
#ifndef NLX
#define NLX 0
#endif
namespace { struct E { uint64_t tag, last; int64_t st; bool v; }; E t[1024]; }
void pf_init() { memset(t, 0, sizeof(t)); }
void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  uint64_t l = addr >> 6; E& e = t[ip % 1024]; bool fired = false;
  if (!e.v || e.tag != ip) { e = {ip, l, 0, true}; }
  else { int64_t s = (int64_t)l - (int64_t)e.last; if (s) { if (s == e.st) for (int d = 1; d <= DEG; d++) { uint64_t p = l + s * d; if ((p >> 6) != (l >> 6)) break; prefetch_line(p << 6, 1); fired = true; } e.st = s; } e.last = l; }
  if (NLX && !fired && !cache_hit) { uint64_t p = l + 1; if ((p >> 6) == (l >> 6)) prefetch_line(p << 6, 1); } }
void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {}
