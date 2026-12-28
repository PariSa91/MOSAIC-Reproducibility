#include "pf_api.h"

namespace {
constexpr unsigned ENTRY_COUNT = 1024;
constexpr int32_t MAX_STRIDE = 32767;

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};

Entry table[ENTRY_COUNT];

unsigned index_for(uint64_t ip) {
  return static_cast<unsigned>(ip % ENTRY_COUNT);
}

bool candidate_in_page(uint64_t line, int64_t candidate) {
  return candidate >= 0 &&
         (static_cast<uint64_t>(candidate) >> 6) == (line >> 6);
}

void issue_stride(uint64_t line, int32_t stride, int degree) {
  const int64_t base = static_cast<int64_t>(line);
  for (int distance = 1; distance <= degree; ++distance) {
    const int64_t candidate = base + static_cast<int64_t>(stride) * distance;
    if (!candidate_in_page(line, candidate))
      break;
    prefetch_line(static_cast<uint64_t>(candidate) << 6, 1);
  }
}
} // namespace

void pf_init() {
  memset(table, 0, sizeof(table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  Entry &entry = table[index_for(ip)];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(entry.last_line);
  if (difference < -MAX_STRIDE || difference > MAX_STRIDE) {
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    return;
  }

  const int32_t stride = static_cast<int32_t>(difference);
  if (stride == 0) {
    entry.stride = 0;
    entry.confidence = 0;
  } else if (stride == entry.stride) {
    if (entry.confidence < 7)
      ++entry.confidence;
  } else {
    entry.stride = stride;
    entry.confidence = 1;
  }

  if (stride != 0 && stride == entry.stride && entry.confidence >= 2) {
    const int degree = entry.confidence >= 5 ? 4 : 3;
    issue_stride(line, stride, degree);
  }

  entry.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  (void)evicted_addr;
}