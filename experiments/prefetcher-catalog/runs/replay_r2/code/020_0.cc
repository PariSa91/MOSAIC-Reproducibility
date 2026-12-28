#include "pf_api.h"

namespace {
constexpr uint32_t SETS = 256;
constexpr uint32_t WAYS = 4;
constexpr int DEGREE = 3;

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};

Entry table[SETS][WAYS];
uint8_t replacement[SETS];

uint32_t set_index(uint64_t ip) {
  ip ^= ip >> 17;
  ip *= 0x9E3779B97F4A7C15ULL;
  ip ^= ip >> 29;
  return static_cast<uint32_t>(ip) & (SETS - 1);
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
  memset(replacement, 0, sizeof(replacement));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  const uint32_t set = set_index(ip);
  Entry *entry = nullptr;

  for (uint32_t way = 0; way < WAYS; ++way) {
    if (table[set][way].valid && table[set][way].tag == ip) {
      entry = &table[set][way];
      replacement[set] = static_cast<uint8_t>((way + 1) % WAYS);
      break;
    }
  }

  if (entry == nullptr) {
    uint32_t way = replacement[set] % WAYS;
    for (uint32_t n = 0; n < WAYS; ++n) {
      const uint32_t candidate = (way + n) % WAYS;
      if (!table[set][candidate].valid) {
        way = candidate;
        break;
      }
    }
    replacement[set] = static_cast<uint8_t>((way + 1) % WAYS);
    entry = &table[set][way];
    entry->tag = ip;
    entry->last_line = line;
    entry->stride = 0;
    entry->confidence = 0;
    entry->valid = 1;
    return;
  }

  int32_t observed_stride = 0;
  if (line > entry->last_line) {
    const uint64_t delta = line - entry->last_line;
    if (delta <= 0x7fffffffULL) observed_stride = static_cast<int32_t>(delta);
  } else if (line < entry->last_line) {
    const uint64_t delta = entry->last_line - line;
    if (delta <= 0x7fffffffULL) observed_stride = -static_cast<int32_t>(delta);
  }
  entry->last_line = line;

  if (observed_stride == 0) {
    entry->stride = 0;
    entry->confidence = 0;
    return;
  }

  if (observed_stride == entry->stride) {
    if (entry->confidence < 7) ++entry->confidence;
  } else {
    entry->stride = observed_stride;
    entry->confidence = 1;
  }
  if (entry->confidence < 2) return;

  for (int distance = 1; distance <= DEGREE; ++distance) {
    uint64_t target;
    if (!make_target(line, entry->stride, distance, target)) break;
    // Do not infer adjacency across a 4 KiB physical page boundary.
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