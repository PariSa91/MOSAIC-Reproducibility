#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 1024;
constexpr int TRACK_ENTRIES = 2048;
constexpr int MAX_ABS_STRIDE = 256;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  int8_t utility;
  uint8_t confidence;
  bool valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint16_t owner_index;
  bool valid;
  bool filled;
  bool used;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry track_table[TRACK_ENTRIES];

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

void adjust_utility(const TrackEntry &t, int delta) {
  if (!t.valid || t.owner_index >= PC_ENTRIES) return;
  PcEntry &owner = pc_table[t.owner_index];
  if (!owner.valid || owner.tag != t.owner_ip) return;
  int value = static_cast<int>(owner.utility) + delta;
  if (value > 6) value = 6;
  if (value < -4) value = -4;
  owner.utility = static_cast<int8_t>(value);
}

int prediction_degree(const PcEntry &e) {
  if (e.utility <= -2) return 1;
  if (e.utility >= 3) return 3;
  return 2;
}

bool make_target(uint64_t line, int64_t stride, int distance, uint64_t &target) {
  const int64_t delta = stride * static_cast<int64_t>(distance);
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
    // Do not assume physically adjacent 4 KiB pages belong to one stream.
    if (target / 64 != line / 64) break;

    const int ti = track_index(target);
    TrackEntry &tracked = track_table[ti];
    if (tracked.valid && tracked.line == target) continue;

    if (prefetch_line(target << 6, 1) == 0) break;
    tracked.line = target;
    tracked.owner_ip = e.tag;
    tracked.owner_index = static_cast<uint16_t>(owner_index);
    tracked.valid = true;
    tracked.filled = false;
    tracked.used = false;
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(track_table, 0, sizeof(track_table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  const int pi = pc_index(ip);
  PcEntry &e = pc_table[pi];

  TrackEntry &tracked = track_table[track_index(line)];
  if (tracked.valid && tracked.line == line && useful_prefetch && !tracked.used) {
    adjust_utility(tracked, 2);
    tracked.used = true;
  }

  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.utility = 0;
    e.valid = true;
    return;
  }

  const int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (stride == 0 || stride > MAX_ABS_STRIDE || stride < -MAX_ABS_STRIDE) {
    e.stride = 0;
    e.confidence = 0;
  } else if (stride == e.stride) {
    if (e.confidence < 3) ++e.confidence;
  } else {
    e.stride = stride;
    e.confidence = 0;
  }

  e.last_line = line;
  if (e.confidence >= 1 && e.stride != 0)
    issue_predictions(e, pi, line);
  (void)cache_hit;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  TrackEntry &incoming = track_table[track_index(line)];
  if (prefetch && incoming.valid && incoming.line == line)
    incoming.filled = true;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry &old = track_table[track_index(evicted_line)];
    if (old.valid && old.line == evicted_line) {
      if (!old.used) adjust_utility(old, -1);
      old.valid = false;
    }
  }
}