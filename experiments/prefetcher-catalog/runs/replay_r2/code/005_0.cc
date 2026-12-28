#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 512;
constexpr uint32_t TRACK_ENTRIES = 1024;
enum : uint8_t { TRACK_EMPTY = 0, TRACK_PENDING = 1, TRACK_FILLED = 2, TRACK_USED = 3 };

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  uint8_t crossed_forward;
  uint8_t crossed_backward;
  uint16_t generation;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

static_assert(sizeof(IpEntry) == 32, "IP table metadata budget changed");
static_assert(sizeof(TrackEntry) == 16, "tracking metadata budget changed");
IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];

uint32_t hash_ip(uint64_t ip) {
  ip ^= ip >> 17;
  ip *= 0x9E3779B97F4A7C15ULL;
  ip ^= ip >> 29;
  return static_cast<uint32_t>(ip) & (IP_ENTRIES - 1);
}

uint32_t hash_line(uint64_t line) {
  line ^= line >> 29;
  line *= 0x9E3779B97F4A7C15ULL;
  line ^= line >> 32;
  return static_cast<uint32_t>(line) & (TRACK_ENTRIES - 1);
}

int find_tracked(uint64_t line) {
  const uint32_t i = hash_line(line);
  return tracked[i].state != TRACK_EMPTY && tracked[i].line == line
             ? static_cast<int>(i) : -1;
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

void remember(uint64_t line, uint16_t owner, uint16_t generation) {
  const uint32_t i = hash_line(line);
  tracked[i] = TrackEntry{line, owner, generation, TRACK_PENDING};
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

  // Consume prediction state on demand; usefulness feedback is credited once.
  const int ti = find_tracked(line);
  if (ti >= 0) {
    TrackEntry old = tracked[ti];
    if (useful_prefetch && old.state != TRACK_USED) {
      adjust_utility(old, 2);
    }
    tracked[ti].state = TRACK_EMPTY;
  }

  const uint32_t slot = hash_ip(ip);
  IpEntry &e = ip_table[slot];
  if (!e.valid || e.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    if (generation == 0) generation = 1;
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.crossed_forward = 0;
    e.crossed_backward = 0;
    e.generation = generation;
    e.valid = 1;
    return;
  }

  int32_t observed = 0;
  if (line > e.last_line) {
    const uint64_t d = line - e.last_line;
    if (d <= 0x7fffffffULL) observed = static_cast<int32_t>(d);
  } else if (line < e.last_line) {
    const uint64_t d = e.last_line - line;
    if (d <= 0x7fffffffULL) observed = -static_cast<int32_t>(d);
  }

  const uint64_t previous_line = e.last_line;
  e.last_line = line;
  if (observed == 0) {
    e.stride = 0;
    e.confidence = 0;
    e.crossed_forward = 0;
    e.crossed_backward = 0;
    return;
  }

  if (observed == e.stride) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.stride = observed;
    e.confidence = 1;
    e.crossed_forward = 0;
    e.crossed_backward = 0;
  }

  if ((previous_line >> 6) != (line >> 6)) {
    if (observed > 0) e.crossed_forward = 1;
    else e.crossed_backward = 1;
  }
  if (e.confidence < 2) return;

  int degree = 3;
  if (e.utility <= -6) degree = 1;
  else if (e.utility <= -3) degree = 2;
  else if (e.utility >= 7 && e.confidence >= 4) degree = 5;
  else if (e.utility >= 3 && e.confidence >= 4) degree = 4;

  const bool boundary_evidence = e.stride > 0
      ? e.crossed_forward != 0 : e.crossed_backward != 0;
  for (int d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target)) break;
    if ((target >> 6) != (line >> 6) && !boundary_evidence) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember(target, static_cast<uint16_t>(slot), e.generation);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int old_index = find_tracked(evicted_addr >> 6);
    if (old_index >= 0) {
      TrackEntry old = tracked[old_index];
      if (old.state == TRACK_FILLED) adjust_utility(old, -1);
      tracked[old_index].state = TRACK_EMPTY;
    }
  }

  if (prefetch) {
    const int index = find_tracked(addr >> 6);
    if (index >= 0 && tracked[index].state == TRACK_PENDING)
      tracked[index].state = TRACK_FILLED;
  }
}