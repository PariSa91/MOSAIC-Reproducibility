#include "pf_api.h"

namespace {
constexpr int ENTRIES = 1024;

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
  uint8_t crossed_forward;
  uint8_t crossed_backward;
};

Entry table[ENTRIES];

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t &target) {
  const int64_t offset = static_cast<int64_t>(stride) * distance;
  if (offset > 0) {
    const uint64_t amount = static_cast<uint64_t>(offset);
    if (line > UINT64_MAX - amount) return false;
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
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  Entry &e = table[static_cast<uint32_t>(ip) % ENTRIES];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.crossed_forward = 0;
    e.crossed_backward = 0;
    e.valid = 1;
    return;
  }

  int32_t observed_stride = 0;
  if (line > e.last_line) {
    const uint64_t delta = line - e.last_line;
    if (delta <= static_cast<uint64_t>(INT32_MAX))
      observed_stride = static_cast<int32_t>(delta);
  } else if (line < e.last_line) {
    const uint64_t delta = e.last_line - line;
    if (delta <= static_cast<uint64_t>(INT32_MAX))
      observed_stride = -static_cast<int32_t>(delta);
  }

  const bool crossed_page = ((line >> 6) != (e.last_line >> 6));
  if (observed_stride == 0) {
    e.stride = 0;
    e.confidence = 0;
    e.crossed_forward = 0;
    e.crossed_backward = 0;
    e.last_line = line;
    return;
  }

  if (observed_stride == e.stride) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.stride = observed_stride;
    e.confidence = 1;
    e.crossed_forward = 0;
    e.crossed_backward = 0;
  }

  // Keep directional evidence only for the currently learned stride.
  if (crossed_page) {
    if (observed_stride > 0) e.crossed_forward = 1;
    else e.crossed_backward = 1;
  }
  e.last_line = line;

  if (e.confidence < 2) return;

  const bool unit_stream = (e.stride == 1 || e.stride == -1);
  const bool boundary_evidence = e.stride > 0
      ? (e.crossed_forward != 0)
      : (e.crossed_backward != 0);
  int degree = (unit_stream && boundary_evidence && e.confidence >= 5) ? 4 : 3;

  for (int d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target)) break;

    // For non-unit strides, and for unit streams without observed crossing
    // evidence, retain the reference prefetcher's physical-page restriction.
    if ((target >> 6) != (line >> 6) &&
        !(unit_stream && boundary_evidence))
      break;

    if (prefetch_line(target << 6, 1) == 0) break;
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