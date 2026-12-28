#include "pf_api.h"

namespace {
constexpr int TABLE_SIZE = 2048;
constexpr int FILTER_SIZE = 4096;
constexpr int MAX_STRIDE_LINES = 256;

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  bool valid;
};

struct FilterEntry {
  uint64_t line;
  bool valid;
};

Entry table[TABLE_SIZE];
FilterEntry issued[FILTER_SIZE];

bool get_stride(uint64_t current, uint64_t previous, int64_t &stride) {
  if (current > previous) {
    uint64_t diff = current - previous;
    if (diff > MAX_STRIDE_LINES) return false;
    stride = static_cast<int64_t>(diff);
  } else {
    uint64_t diff = previous - current;
    if (diff > MAX_STRIDE_LINES) return false;
    stride = -static_cast<int64_t>(diff);
  }
  return stride != 0;
}

bool add_stride(uint64_t line, int64_t stride, int distance, uint64_t &target) {
  int64_t offset = stride * static_cast<int64_t>(distance);
  if (offset > 0) {
    uint64_t amount = static_cast<uint64_t>(offset);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    uint64_t amount = static_cast<uint64_t>(-offset);
    if (line < amount) return false;
    target = line - amount;
  }
  // Avoid assuming that the next physical page is the next virtual page.
  return (target >> 6) == (line >> 6);
}

bool already_issued(uint64_t line) {
  FilterEntry &entry = issued[line % FILTER_SIZE];
  return entry.valid && entry.line == line;
}

void remember_issued(uint64_t line) {
  FilterEntry &entry = issued[line % FILTER_SIZE];
  entry.line = line;
  entry.valid = true;
}
}

void pf_init() {
  memset(table, 0, sizeof(table));
  memset(issued, 0, sizeof(issued));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  Entry &entry = table[ip % TABLE_SIZE];

  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.valid = true;
    return;
  }

  int64_t observed_stride = 0;
  if (!get_stride(line, entry.last_line, observed_stride)) {
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    return;
  }

  if (observed_stride == entry.stride) {
    if (entry.confidence < 7) ++entry.confidence;
  } else {
    entry.stride = observed_stride;
    entry.confidence = 1;
  }
  entry.last_line = line;

  if (entry.confidence < 2) return;

  // Increase lookahead only after the PC has demonstrated sustained stability.
  const int degree = entry.confidence >= 4 ? 3 : 2;
  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t target = 0;
    if (!add_stride(line, entry.stride, distance, target)) break;
    if (already_issued(target)) continue;

    // Keep near predictions in L1; place the farthest lookahead in L2.
    const int fill_l1 = (distance < degree) ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) != 0) remember_issued(target);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  (void)evicted_addr;
}