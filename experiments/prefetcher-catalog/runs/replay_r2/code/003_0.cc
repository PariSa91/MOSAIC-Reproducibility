#include "pf_api.h"

namespace {
constexpr int IP_ENTRIES = 512;
constexpr int TRACK_ENTRIES = 1024;
constexpr uint8_t TRACK_PENDING = 1;
constexpr uint8_t TRACK_FILLED_UNUSED = 2;
constexpr uint8_t TRACK_FILLED_USED = 3;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  uint16_t generation;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];

uint32_t ip_hash(uint64_t ip) {
  ip ^= ip >> 17;
  ip *= 0x9E3779B97F4A7C15ULL;
  ip ^= ip >> 29;
  return static_cast<uint32_t>(ip) & (IP_ENTRIES - 1);
}

uint32_t track_hash(uint64_t line) {
  line ^= line >> 29;
  line *= 0x9E3779B97F4A7C15ULL;
  line ^= line >> 32;
  return static_cast<uint32_t>(line) & (TRACK_ENTRIES - 1);
}

int find_tracked(uint64_t line) {
  const uint32_t idx = track_hash(line);
  return tracked[idx].state != 0 && tracked[idx].line == line
             ? static_cast<int>(idx)
             : -1;
}

void forget_tracked(uint64_t line) {
  const int idx = find_tracked(line);
  if (idx >= 0) tracked[idx].state = 0;
}

void adjust_utility(const TrackEntry &t, int amount) {
  if (t.owner >= IP_ENTRIES) return;
  IpEntry &e = ip_table[t.owner];
  if (!e.valid || e.generation != t.generation) return;
  int value = static_cast<int>(e.utility) + amount;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  e.utility = static_cast<int8_t>(value);
}

void remember(uint64_t line, uint16_t owner, uint16_t generation) {
  tracked[track_hash(line)] = TrackEntry{line, owner, generation, TRACK_PENDING};
}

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
  memset(ip_table, 0, sizeof(ip_table));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  const int demand_track = find_tracked(line);
  if (demand_track >= 0) {
    TrackEntry old = tracked[demand_track];
    if (useful_prefetch && old.state != TRACK_FILLED_USED) {
      adjust_utility(old, 2);
      tracked[demand_track].state = TRACK_FILLED_USED;
    }
    // The demand has consumed this prediction, whether or not it was useful.
    tracked[demand_track].state = 0;
  }

  const uint32_t slot = ip_hash(ip);
  IpEntry &e = ip_table[slot];
  if (!e.valid || e.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    if (generation == 0) generation = 1;
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.generation = generation;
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

  int degree = 3;
  if (e.utility <= -4) degree = 1;
  else if (e.utility <= -2) degree = 2;
  else if (e.utility >= 5 && e.confidence >= 4) degree = 5;
  else if (e.utility >= 2 && e.confidence >= 3) degree = 4;
  if (e.confidence >= 6 && degree < 4 && e.utility >= 0) ++degree;

  for (int d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target)) break;
    // Do not assume that successive physical pages are adjacent.
    if ((target >> 6) != (line >> 6)) break;
    if (find_tracked(target) >= 0) continue;

    // Keep the nearest predictions in L1D; stage farther ones in L2.
    const int fill_l1 = d <= 2 ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) == 0) break;
    remember(target, static_cast<uint16_t>(slot), e.generation);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int idx = find_tracked(evicted_addr >> 6);
    if (idx >= 0) {
      TrackEntry old = tracked[idx];
      if (old.state == TRACK_FILLED_UNUSED) adjust_utility(old, -1);
      tracked[idx].state = 0;
    }
  }

  if (prefetch) {
    const int idx = find_tracked(addr >> 6);
    if (idx >= 0 && tracked[idx].state == TRACK_PENDING)
      tracked[idx].state = TRACK_FILLED_UNUSED;
  }
}