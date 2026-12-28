#include "pf_api.h"

namespace {
constexpr int IP_ENTRIES = 512;
constexpr int TRACK_ENTRIES = 1024;
constexpr uint8_t TRACK_EMPTY = 0;
constexpr uint8_t TRACK_TOMBSTONE = 1;
constexpr uint8_t TRACK_PENDING = 2;
constexpr uint8_t TRACK_FILLED_UNUSED = 3;
constexpr uint8_t TRACK_FILLED_USED = 4;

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
uint32_t replacement_cursor;

uint32_t track_hash(uint64_t line) {
  line ^= line >> 29;
  line *= 0x9E3779B97F4A7C15ULL;
  line ^= line >> 32;
  return static_cast<uint32_t>(line) & (TRACK_ENTRIES - 1);
}

int find_tracked(uint64_t line) {
  uint32_t pos = track_hash(line);
  for (int n = 0; n < TRACK_ENTRIES; ++n) {
    const TrackEntry &e = tracked[pos];
    if (e.state == TRACK_EMPTY) return -1;
    if (e.state != TRACK_TOMBSTONE && e.line == line)
      return static_cast<int>(pos);
    pos = (pos + 1) & (TRACK_ENTRIES - 1);
  }
  return -1;
}

void insert_tracked(uint64_t line, uint16_t owner, uint16_t generation) {
  uint32_t pos = track_hash(line);
  int first_tombstone = -1;
  for (int n = 0; n < TRACK_ENTRIES; ++n) {
    TrackEntry &e = tracked[pos];
    if (e.state == TRACK_EMPTY) {
      const int dst = first_tombstone >= 0 ? first_tombstone : static_cast<int>(pos);
      tracked[dst] = TrackEntry{line, owner, generation, TRACK_PENDING};
      return;
    }
    if (e.state == TRACK_TOMBSTONE) {
      if (first_tombstone < 0) first_tombstone = static_cast<int>(pos);
    } else if (e.line == line) {
      return;
    }
    pos = (pos + 1) & (TRACK_ENTRIES - 1);
  }

  if (first_tombstone >= 0) {
    tracked[first_tombstone] = TrackEntry{line, owner, generation, TRACK_PENDING};
  } else {
    const int dst = static_cast<int>(replacement_cursor++ & (TRACK_ENTRIES - 1));
    tracked[dst] = TrackEntry{line, owner, generation, TRACK_PENDING};
  }
}

void remove_tracked(uint64_t line) {
  const int idx = find_tracked(line);
  if (idx >= 0) tracked[idx].state = TRACK_TOMBSTONE;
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
}

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(tracked, 0, sizeof(tracked));
  replacement_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  const int demand_track = find_tracked(line);
  if (demand_track >= 0) {
    TrackEntry &t = tracked[demand_track];
    if (useful_prefetch && t.state != TRACK_FILLED_USED) {
      adjust_utility(t, 2);
      t.state = TRACK_FILLED_USED;
    }
    // The demand has arrived; do not retain stale pending/filled tracking.
    t.state = TRACK_TOMBSTONE;
  }

  uint32_t slot = static_cast<uint32_t>(ip ^ (ip >> 11) ^ (ip >> 23));
  slot &= IP_ENTRIES - 1;
  IpEntry &e = ip_table[slot];
  if (!e.valid || e.tag != ip) {
    const uint16_t next_generation = static_cast<uint16_t>(e.generation + 1);
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.generation = next_generation ? next_generation : 1;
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

  // Require a repeated stride before issuing predictions.
  if (e.confidence < 2) return;

  int degree = 3;
  if (e.utility <= -5) degree = 1;
  else if (e.utility <= -2) degree = 2;
  else if (e.utility >= 5 && e.confidence >= 4) degree = 4;

  for (int d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target)) break;
    // Physical pages need not be adjacent; avoid extrapolating across one.
    if ((target >> 6) != (line >> 6)) break;
    if (find_tracked(target) >= 0) continue;

    if (prefetch_line(target << 6, 1) == 0) break;
    insert_tracked(target, static_cast<uint16_t>(slot), e.generation);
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
      TrackEntry old = tracked[idx];
      if (old.state == TRACK_FILLED_UNUSED) adjust_utility(old, -1);
      tracked[idx].state = TRACK_TOMBSTONE;
    }
  }

  if (prefetch) {
    const uint64_t line = addr >> 6;
    const int idx = find_tracked(line);
    if (idx >= 0 && tracked[idx].state == TRACK_PENDING)
      tracked[idx].state = TRACK_FILLED_UNUSED;
  }
}