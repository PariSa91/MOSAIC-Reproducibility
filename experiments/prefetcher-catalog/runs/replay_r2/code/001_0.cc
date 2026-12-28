#include "pf_api.h"

namespace {
constexpr int IP_ENTRIES = 512;
constexpr int TRACK_ENTRIES = 1024;
constexpr uint8_t TRACK_EMPTY = 0;
constexpr uint8_t TRACK_PENDING = 1;
constexpr uint8_t TRACK_FILLED_UNUSED = 2;
constexpr uint8_t TRACK_FILLED_USED = 3;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t owner_cookie;
  uint8_t state;
};

IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];

uint32_t track_hash(uint64_t line) {
  line ^= line >> 29;
  line *= 0x9E3779B97F4A7C15ULL;
  line ^= line >> 32;
  return static_cast<uint32_t>(line) & (TRACK_ENTRIES - 1);
}

int find_tracked(uint64_t line) {
  const TrackEntry &e = tracked[track_hash(line)];
  return e.state != TRACK_EMPTY && e.line == line
             ? static_cast<int>(track_hash(line))
             : -1;
}

void adjust_utility(const TrackEntry &t, int amount) {
  if (t.owner >= IP_ENTRIES) return;
  IpEntry &e = ip_table[t.owner];
  if (!e.valid || static_cast<uint16_t>(e.tag) != t.owner_cookie) return;
  int value = static_cast<int>(e.utility) + amount;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  e.utility = static_cast<int8_t>(value);
}

void remember_prefetch(uint64_t line, uint16_t owner, uint16_t cookie) {
  TrackEntry &t = tracked[track_hash(line)];
  t.line = line;
  t.owner = owner;
  t.owner_cookie = cookie;
  t.state = TRACK_PENDING;
}

bool predict_target(uint64_t line, int32_t stride, int distance,
                    uint64_t &target) {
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

  if (useful_prefetch) {
    const int idx = find_tracked(line);
    if (idx >= 0) {
      TrackEntry &t = tracked[idx];
      if (t.state != TRACK_FILLED_USED) {
        adjust_utility(t, 2);
        t.state = TRACK_FILLED_USED;
      }
    }
  }

  const uint32_t slot = static_cast<uint32_t>(ip) & (IP_ENTRIES - 1);
  IpEntry &e = ip_table[slot];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.valid = 1;
    return;
  }

  int32_t observed_stride = 0;
  if (line >= e.last_line) {
    const uint64_t delta = line - e.last_line;
    if (delta <= static_cast<uint64_t>(INT32_MAX))
      observed_stride = static_cast<int32_t>(delta);
  } else {
    const uint64_t delta = e.last_line - line;
    if (delta <= static_cast<uint64_t>(INT32_MAX))
      observed_stride = -static_cast<int32_t>(delta);
  }

  if (observed_stride == 0) {
    e.stride = 0;
    e.confidence = 0;
    e.last_line = line;
    return;
  }

  if (observed_stride == e.stride) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.stride = observed_stride;
    e.confidence = 1;
  }
  e.last_line = line;

  if (e.confidence < 2) return;

  int degree = 3;
  if (e.confidence >= 5) degree = 6;
  else if (e.confidence >= 3) degree = 4;
  if (e.utility <= -5) degree = 1;
  else if (e.utility <= -2 && degree > 2) degree = 2;
  else if (e.utility >= 4 && degree < 6) ++degree;

  const uint16_t cookie = static_cast<uint16_t>(e.tag);
  for (int d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!predict_target(line, e.stride, d, target)) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember_prefetch(target, static_cast<uint16_t>(slot), cookie);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int idx = find_tracked(old_line);
    if (idx >= 0) {
      TrackEntry &t = tracked[idx];
      if (t.state == TRACK_FILLED_UNUSED) adjust_utility(t, -1);
      t.state = TRACK_EMPTY;
    }
  }

  if (prefetch) {
    const uint64_t line = addr >> 6;
    const int idx = find_tracked(line);
    if (idx >= 0 && tracked[idx].state == TRACK_PENDING)
      tracked[idx].state = TRACK_FILLED_UNUSED;
  }
}