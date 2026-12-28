#include "pf_api.h"

namespace {
constexpr uint32_t SET_BITS = 9;
constexpr uint32_t NUM_SETS = 1u << SET_BITS;
constexpr uint32_t NUM_WAYS = 2;
constexpr int DEGREE = 3;

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};

Entry table[NUM_SETS][NUM_WAYS];
uint8_t lru_way[NUM_SETS];

uint32_t set_index(uint64_t ip) {
  ip ^= ip >> 17;
  ip *= 0x9E3779B97F4A7C15ULL;
  ip ^= ip >> 29;
  return static_cast<uint32_t>(ip) & (NUM_SETS - 1);
}

Entry &lookup(uint64_t ip, uint32_t set) {
  for (uint32_t way = 0; way < NUM_WAYS; ++way) {
    Entry &e = table[set][way];
    if (e.valid && e.tag == ip) {
      lru_way[set] = static_cast<uint8_t>(way ^ 1u);
      return e;
    }
  }

  uint32_t victim = lru_way[set];
  if (!table[set][0].valid) victim = 0;
  else if (!table[set][1].valid) victim = 1;

  Entry &e = table[set][victim];
  e.tag = ip;
  e.valid = 1;
  e.last_line = 0;
  e.stride = 0;
  e.confidence = 0;
  lru_way[set] = static_cast<uint8_t>(victim ^ 1u);
  return e;
}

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
  memset(lru_way, 0, sizeof(lru_way));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  const uint32_t set = set_index(ip);
  Entry &e = lookup(ip, set);

  if (e.last_line == 0 && e.confidence == 0 && e.stride == 0) {
    e.last_line = line;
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

  for (int distance = 1; distance <= DEGREE; ++distance) {
    uint64_t target;
    if (!make_target(line, e.stride, distance, target)) break;
    // Avoid assuming adjacent physical pages have the same access stream.
    if ((target >> 6) != (line >> 6)) break;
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