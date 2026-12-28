#include "pf_api.h"
// IP-stride: a PC-indexed table remembers the last line and the last stride of each load instruction.
// When the same stride is seen twice in a row, prefetch DEGREE lines ahead along it, inside the 4 KiB page.
namespace {
const int ENTRIES = 1024;
#define DEGREE 6
struct Entry { uint64_t tag; uint64_t last_line; int64_t stride; bool valid; };
Entry table[ENTRIES];
}
void pf_init() { memset(table, 0, sizeof(table)); }
void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  uint64_t line = addr >> 6;
  Entry &e = table[ip % ENTRIES];
  if (!e.valid || e.tag != ip) { e.valid = true; e.tag = ip; e.last_line = line; e.stride = 0; return; }
  int64_t stride = (int64_t)line - (int64_t)e.last_line;
  if (stride != 0) {
    if (stride == e.stride) {
      for (int d = 1; d <= DEGREE; d++) {
        uint64_t pf = line + (uint64_t)(stride * d);
        if ((pf >> 6) != (line >> 6)) break;          // stay inside the page (64 lines)
        prefetch_line(pf << 6, 1);
      }
    }
    e.stride = stride;
  }
  e.last_line = line;
}
void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {}