#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 2048;
constexpr int TRACK_ENTRIES = 4096;
constexpr int MAX_ABS_STRIDE = 256;
constexpr uint64_t PENDING_TTL = 1024;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  bool valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint64_t age;
  uint16_t owner_index;
  bool valid;
  bool filled;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry track_table[TRACK_ENTRIES];
uint64_t operate_age;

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
  PcEntry &owner = pc_table[index];
  if (!owner.valid || owner.tag != owner_ip) return;
  int value = static_cast<int>(owner.utility) + delta;
  if (value > 8) value = 8;
  if (value < -6) value = -6;
  owner.utility = static_cast<int8_t>(value);
}

int prediction_degree(const PcEntry &e) {
  if (e.utility <= -4) return 1;
  if (e.utility <= -2) return 2;
  if (e.confidence >= 2 && e.utility >= 4) return 4;
  return 3;
}

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t &target) {
  const int64_t delta = static_cast<int64_t>(stride) * distance;
  if (delta >= 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-delta);
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}

void issue_predictions(PcEntry &e, int owner_index, uint64_t line) {
  const int degree = prediction_degree(e);
  for (int d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target)) break;
    // Avoid assuming that the next physical page continues this stream.
    if ((target >> 6) != (line >> 6)) break;

    TrackEntry &tracked = track_table[track_index(target)];
    if (tracked.valid && tracked.line == target) {
      if (tracked.filled || operate_age - tracked.age <= PENDING_TTL)
        continue;
      tracked.valid = false;
    }

    if (prefetch_line(target << 6, 1) == 0) break;
    tracked.line = target;
    tracked.owner_ip = e.tag;
    tracked.owner_index = static_cast<uint16_t>(owner_index);
    tracked.age = operate_age;
    tracked.valid = true;
    tracked.filled = false;
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(track_table, 0, sizeof(track_table));
  operate_age = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++operate_age;
  const uint64_t line = addr >> 6;

  TrackEntry &accessed = track_table[track_index(line)];
  if (accessed.valid && accessed.line == line) {
    if (useful_prefetch)
      adjust_utility(accessed.owner_index, accessed.owner_ip, 2);
    // The demand access makes another request for this line unnecessary.
    accessed.valid = false;
  }

  const int pi = pc_index(ip);
  PcEntry &e = pc_table[pi];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.valid = true;
    return;
  }

  const int64_t diff = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (diff == 0 || diff > MAX_ABS_STRIDE || diff < -MAX_ABS_STRIDE) {
    e.stride = 0;
    e.confidence = 0;
  } else {
    const int32_t stride = static_cast<int32_t>(diff);
    if (stride == e.stride) {
      if (e.confidence < 3) ++e.confidence;
    } else {
      e.stride = stride;
      e.confidence = 0;
    }
  }

  e.last_line = line;
  if (e.confidence >= 1 && e.stride != 0)
    issue_predictions(e, pi, line);
  (void)cache_hit;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry &old = track_table[track_index(evicted_line)];
    if (old.valid && old.line == evicted_line) {
      if (old.filled)
        adjust_utility(old.owner_index, old.owner_ip, -1);
      old.valid = false;
    }
  }

  const uint64_t line = addr >> 6;
  TrackEntry &incoming = track_table[track_index(line)];
  if (incoming.valid && incoming.line == line) {
    if (prefetch) {
      incoming.filled = true;
    } else {
      incoming.valid = false;
    }
  }
}