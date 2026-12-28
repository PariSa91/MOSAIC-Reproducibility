#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 1024;
constexpr int L1_DEGREE = 3;
constexpr int L2_DISTANCES[] = {5, 7};

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};

Entry table[IP_ENTRIES];

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t &target) {
  const int64_t offset = static_cast<int64_t>(stride) * distance;
  const uint64_t max_line = UINT64_MAX >> 6;
  if (offset > 0) {
    const uint64_t amount = static_cast<uint64_t>(offset);
    if (line > max_line || amount > max_line - line) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-offset);
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}
}

void pf_init() {
  memset(table, 0, sizeof(table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)useful_prefetch;
  (void)type;
  const uint64_t line = addr >> 6;
  Entry &e = table[static_cast<uint32_t>(ip) % IP_ENTRIES];

  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.valid = 1;
    return;
  }

  int32_t observed_stride = 0;
  if (line > e.last_line) {
    const uint64_t delta = line - e.last_line;
    if (delta <= 0x7fffffffULL) observed_stride = static_cast<int32_t>(delta);
  } else if (line < e.last_line) {
    const uint64_t delta = e.last_line - line;
    if (delta <= 0x7fffffffULL) observed_stride = -static_cast<int32_t>(delta);
  }
  e.last_line = line;

  if (observed_stride == 0) {
    e.stride = 0;
    e.confidence = 0;
    return;
  }
  if (observed_stride == e.stride) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.stride = observed_stride;
    e.confidence = 1;
  }
  if (e.confidence < 2) return;

  // Retain the reference L1 behavior for every confirmed stride.
  for (int distance = 1; distance <= L1_DEGREE; ++distance) {
    uint64_t target;
    if (!make_target(line, e.stride, distance, target)) break;
    if ((target >> 6) != (line >> 6)) break;
    if (prefetch_line(target << 6, 1) == 0) return;
  }

  // Distant requests are more useful on stable streams and when the demand
  // missed in L1. Keep them in L2 to limit L1 capacity and replacement pressure.
  if (cache_hit || e.confidence < 4) return;
  for (int distance : L2_DISTANCES) {
    uint64_t target;
    if (!make_target(line, e.stride, distance, target)) break;
    if ((target >> 6) != (line >> 6)) break;
    if (prefetch_line(target << 6, 0) == 0) break;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  (void)evicted_addr;
}