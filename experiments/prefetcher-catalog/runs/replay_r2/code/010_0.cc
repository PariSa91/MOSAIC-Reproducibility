#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 512;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t last_delta;
  int32_t older_delta;
  uint8_t stable_confidence;
  uint8_t alternating_confidence;
  uint8_t valid;
};

IpEntry ip_table[IP_ENTRIES];

uint32_t hash_ip(uint64_t ip) {
  ip ^= ip >> 17;
  ip *= 0x9E3779B97F4A7C15ULL;
  ip ^= ip >> 29;
  return static_cast<uint32_t>(ip) & (IP_ENTRIES - 1);
}

bool add_delta(uint64_t line, int32_t delta, uint64_t &target) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint32_t>(delta);
    if (line > (UINT64_MAX >> 6) - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (line < amount) return false;
    target = line - amount;
  }
  return target <= (UINT64_MAX >> 6);
}

int32_t get_delta(uint64_t line, uint64_t previous) {
  if (line > previous) {
    const uint64_t distance = line - previous;
    return distance <= 0x7fffffffULL ? static_cast<int32_t>(distance) : 0;
  }
  if (line < previous) {
    const uint64_t distance = previous - line;
    return distance <= 0x7fffffffULL ? -static_cast<int32_t>(distance) : 0;
  }
  return 0;
}

void issue_stable(uint64_t line, int32_t stride, int degree) {
  uint64_t target = line;
  for (int d = 0; d < degree; ++d) {
    if (!add_delta(target, stride, target)) break;
    if (prefetch_line(target << 6, 1) == 0) break;
  }
}

void issue_alternating(uint64_t line, int32_t older_delta, int32_t last_delta) {
  uint64_t target = line;
  for (int d = 0; d < 3; ++d) {
    // Following the observed A,B,A,B sequence, the next delta is A.
    const int32_t next_delta = (d & 1) ? last_delta : older_delta;
    if (next_delta == 0 || !add_delta(target, next_delta, target)) break;
    if (prefetch_line(target << 6, 1) == 0) break;
  }
}
}

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  IpEntry &entry = ip_table[hash_ip(ip)];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.last_delta = 0;
    entry.older_delta = 0;
    entry.stable_confidence = 0;
    entry.alternating_confidence = 0;
    entry.valid = 1;
    return;
  }

  const int32_t delta = get_delta(line, entry.last_line);
  entry.last_line = line;
  if (delta == 0) {
    entry.last_delta = 0;
    entry.older_delta = 0;
    entry.stable_confidence = 0;
    entry.alternating_confidence = 0;
    return;
  }

  const int32_t previous_delta = entry.last_delta;
  const int32_t two_ago_delta = entry.older_delta;

  if (delta == previous_delta) {
    if (entry.stable_confidence < 15) ++entry.stable_confidence;
    entry.alternating_confidence = 0;
  } else {
    entry.stable_confidence = 1;
    if (two_ago_delta != 0 && delta == two_ago_delta) {
      if (entry.alternating_confidence < 15) ++entry.alternating_confidence;
    } else {
      entry.alternating_confidence = 0;
    }
  }

  entry.older_delta = previous_delta;
  entry.last_delta = delta;

  if (entry.stable_confidence >= 2) {
    int degree = 3;
    if (entry.stable_confidence >= 6) degree = 5;
    else if (entry.stable_confidence >= 4) degree = 4;
    issue_stable(line, delta, degree);
  } else if (entry.alternating_confidence >= 2 &&
             entry.older_delta != 0 && entry.last_delta != 0) {
    issue_alternating(line, entry.older_delta, entry.last_delta);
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