#include "pf_api.h"

namespace {
constexpr int ENTRIES = 512;
constexpr int DEGREE = 3;
constexpr int MAX_ABS_STRIDE = 256;

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  uint64_t frontier;
  int64_t stride;
  uint8_t confidence;
  bool valid;
  bool frontier_valid;
};

Entry table[ENTRIES];

bool make_target(uint64_t line, int64_t stride, int distance, uint64_t &target) {
  // Strides are bounded before prediction, so this multiplication is safe.
  int64_t delta = stride * distance;
  if (delta >= 0) {
    uint64_t amount = static_cast<uint64_t>(delta);
    if (line > ~uint64_t(0) - amount) return false;
    target = line + amount;
  } else {
    uint64_t amount = static_cast<uint64_t>(-delta);
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}

void issue_predictions(Entry &e, uint64_t line) {
  const bool forward = e.stride > 0;
  for (int d = 1; d <= DEGREE; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target)) break;
    // Avoid speculative accesses across a 4 KiB boundary.
    if ((target >> 6) / 64 != (line >> 6) / 64) break;

    if (e.frontier_valid) {
      if (forward && target <= e.frontier) continue;
      if (!forward && target >= e.frontier) continue;
    }

    int fill_l1 = (d <= 2) ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) != 0) {
      e.frontier = target;
      e.frontier_valid = true;
    } else {
      // Requests are issued in stream order; retry the first unaccepted
      // frontier on a later demand rather than advancing past it.
      break;
    }
  }
}
}

void pf_init() {
  memset(table, 0, sizeof(table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  uint64_t line = addr >> 6;
  Entry &e = table[(ip ^ (ip >> 11) ^ (ip >> 23)) % ENTRIES];

  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.frontier_valid = false;
    e.valid = true;
    return;
  }

  int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (stride == 0 || stride > MAX_ABS_STRIDE || stride < -MAX_ABS_STRIDE) {
    e.stride = 0;
    e.confidence = 0;
    e.frontier_valid = false;
  } else if (stride == e.stride) {
    if (e.confidence < 3) ++e.confidence;
  } else {
    e.stride = stride;
    e.confidence = 0;
    e.frontier_valid = false;
  }

  e.last_line = line;
  if (e.confidence >= 2 && e.stride != 0)
    issue_predictions(e, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  (void)evicted_addr;
}