#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int TRACK_ENTRIES = 512;
constexpr int MAX_ABS_STRIDE = 1024;
constexpr uint32_t PENDING_TTL = 2048;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint32_t age;
  uint16_t owner_index;
  uint8_t valid;
  uint8_t filled;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry track_table[TRACK_ENTRIES];
uint32_t operate_age;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

int pc_index(uint64_t ip) {
  return static_cast<int>(mix64(ip) % PC_ENTRIES);
}

int track_index(uint64_t line) {
  return static_cast<int>(mix64(line) % TRACK_ENTRIES);
}

void adjust_utility(uint16_t index, uint64_t owner_ip, int delta) {
  if (index >= PC_ENTRIES) return;
  PcEntry &e = pc_table[index];
  if (!e.valid || e.tag != owner_ip) return;
  int value = static_cast<int>(e.utility) + delta;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  e.utility = static_cast<int8_t>(value);
}

int prediction_degree(const PcEntry &e) {
  if (e.utility <= -4) return 1;
  if (e.utility <= -2) return 2;
  if (e.utility >= 5) return 4;
  return 3;
}

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t &target) {
  const int64_t delta = static_cast<int64_t>(stride) * distance;
  if (delta >= 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > ~uint64_t(0) - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-delta);
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}

bool already_tracked(uint64_t line) {
  TrackEntry &t = track_table[track_index(line)];
  if (!t.valid || t.line != line) return false;
  if (!t.filled && static_cast<uint32_t>(operate_age - t.age) > PENDING_TTL) {
    t.valid = 0;
    return false;
  }
  return true;
}

void issue_predictions(const PcEntry &e, int owner_index, uint64_t line) {
  const int degree = prediction_degree(e);
  for (int d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target)) break;
    if ((target >> 6) != (line >> 6)) break;
    if (target > (~uint64_t(0) >> 6)) break;
    if (already_tracked(target)) continue;

    if (prefetch_line(target << 6, 1) == 0) break;
    TrackEntry &t = track_table[track_index(target)];
    t.line = target;
    t.owner_ip = e.tag;
    t.owner_index = static_cast<uint16_t>(owner_index);
    t.age = operate_age;
    t.valid = 1;
    t.filled = 0;
  }
}

void account_eviction(uint64_t line) {
  TrackEntry &t = track_table[track_index(line)];
  if (t.valid && t.line == line) {
    if (t.filled)
      adjust_utility(t.owner_index, t.owner_ip, -1);
    t.valid = 0;
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(track_table, 0, sizeof(track_table));
  operate_age = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_age;
  const uint64_t line = addr >> 6;

  TrackEntry &accessed = track_table[track_index(line)];
  if (accessed.valid && accessed.line == line) {
    if (useful_prefetch)
      adjust_utility(accessed.owner_index, accessed.owner_ip, 2);
    accessed.valid = 0;
  }

  const int pi = pc_index(ip);
  PcEntry &e = pc_table[pi];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.valid = 1;
    return;
  }

  int32_t stride = 0;
  if (line > e.last_line && line - e.last_line <= MAX_ABS_STRIDE)
    stride = static_cast<int32_t>(line - e.last_line);
  else if (line < e.last_line && e.last_line - line <= MAX_ABS_STRIDE)
    stride = -static_cast<int32_t>(e.last_line - line);

  if (stride == 0) {
    e.stride = 0;
    e.confidence = 0;
  } else if (stride == e.stride) {
    if (e.confidence < 3) ++e.confidence;
  } else {
    e.stride = stride;
    e.confidence = 1;
  }
  e.last_line = line;

  if (e.confidence >= 2 && e.stride != 0)
    issue_predictions(e, pi, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0)
    account_eviction(evicted_addr >> 6);

  const uint64_t line = addr >> 6;
  TrackEntry &incoming = track_table[track_index(line)];
  if (incoming.valid && incoming.line == line) {
    if (prefetch) {
      incoming.filled = 1;
    } else {
      incoming.valid = 0;
    }
  }
}