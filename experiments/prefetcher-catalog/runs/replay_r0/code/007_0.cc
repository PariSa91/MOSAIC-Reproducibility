#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int TRACK_SETS = 128;
constexpr int TRACK_WAYS = 4;
constexpr uint32_t TRACK_LIFETIME = 1024;
constexpr uint64_t MAX_STRIDE = 256;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t score;
  uint8_t crossed_page;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint32_t stamp;
  uint16_t owner_slot;
  uint8_t valid;
  uint8_t l1_requested;
  uint8_t filled;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry tracked[TRACK_SETS * TRACK_WAYS];
uint8_t track_replace[TRACK_SETS];
uint32_t operation_tick;

unsigned track_set(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 8) ^ (line >> 17)) % TRACK_SETS);
}

int find_track(uint64_t line) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    const int idx = static_cast<int>(base + static_cast<unsigned>(way));
    TrackEntry &t = tracked[idx];
    if (t.valid && static_cast<uint32_t>(operation_tick - t.stamp) > TRACK_LIFETIME)
      t.valid = 0;
    if (t.valid && t.line == line)
      return idx;
  }
  return -1;
}

void adjust_score(const TrackEntry &t, int delta) {
  const int slot = static_cast<int>(t.owner_slot);
  if (slot < 0 || slot >= PC_ENTRIES)
    return;
  PcEntry &e = pc_table[slot];
  if (!e.valid || e.tag != t.owner_ip)
    return;
  int score = static_cast<int>(e.score) + delta;
  if (score < 0) score = 0;
  if (score > 15) score = 15;
  e.score = static_cast<uint8_t>(score);
}

void record_track(uint64_t line, int owner_slot, uint64_t owner_ip, bool l1_requested) {
  const unsigned set = track_set(line);
  const unsigned base = set * TRACK_WAYS;
  int idx = -1;
  uint32_t greatest_age = 0;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    const int candidate = static_cast<int>(base + static_cast<unsigned>(way));
    TrackEntry &t = tracked[candidate];
    if (t.valid && static_cast<uint32_t>(operation_tick - t.stamp) > TRACK_LIFETIME)
      t.valid = 0;
    if (!t.valid) {
      idx = candidate;
      break;
    }
    const uint32_t age = static_cast<uint32_t>(operation_tick - t.stamp);
    if (idx < 0 || age > greatest_age) {
      idx = candidate;
      greatest_age = age;
    }
  }
  if (idx < 0) return;
  TrackEntry &t = tracked[idx];
  t.line = line;
  t.owner_ip = owner_ip;
  t.owner_slot = static_cast<uint16_t>(owner_slot);
  t.stamp = operation_tick;
  t.l1_requested = static_cast<uint8_t>(l1_requested);
  t.filled = 0;
  t.valid = 1;
  track_replace[set] = static_cast<uint8_t>((idx - static_cast<int>(base) + 1) % TRACK_WAYS);
}

bool get_stride(uint64_t current, uint64_t previous, int32_t &stride) {
  if (current > previous) {
    const uint64_t diff = current - previous;
    if (diff == 0 || diff > MAX_STRIDE) return false;
    stride = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = previous - current;
    if (diff == 0 || diff > MAX_STRIDE) return false;
    stride = -static_cast<int32_t>(diff);
  }
  return true;
}

bool make_target(uint64_t line, int32_t stride, int degree, uint64_t &target) {
  const int64_t delta = static_cast<int64_t>(stride) * degree;
  if (delta > 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-delta);
    if (line < amount) return false;
    target = line - amount;
  }
  return target <= (UINT64_MAX >> 6);
}

int lookahead_for_score(uint8_t score) {
  if (score <= 2) return 1;
  if (score <= 5) return 2;
  if (score <= 9) return 3;
  if (score <= 12) return 4;
  return 6;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(tracked, 0, sizeof(tracked));
  memset(track_replace, 0, sizeof(track_replace));
  operation_tick = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operation_tick;
  const uint64_t line = addr >> 6;

  const int demand_track = find_track(line);
  if (demand_track >= 0) {
    const TrackEntry used = tracked[demand_track];
    if (useful_prefetch && used.l1_requested)
      adjust_score(used, 2);
    tracked[demand_track].valid = 0;
  }

  const int slot = static_cast<int>(ip % PC_ENTRIES);
  PcEntry &e = pc_table[slot];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.score = 7;
    e.crossed_page = 0;
    e.valid = 1;
    return;
  }

  int32_t observed_stride = 0;
  const bool in_range = get_stride(line, e.last_line, observed_stride);
  bool confirmed = false;
  if (in_range) {
    if (observed_stride == e.stride && e.confidence != 0) {
      if (e.confidence < 3) ++e.confidence;
      confirmed = true;
      if ((line >> 6) != (e.last_line >> 6))
        e.crossed_page = 1;
    } else {
      e.stride = observed_stride;
      e.confidence = 1;
      e.crossed_page = 0;
    }
  } else if (line != e.last_line) {
    e.stride = 0;
    e.confidence = 0;
    e.crossed_page = 0;
  }
  e.last_line = line;

  if (!confirmed || e.confidence < 2)
    return;

  int lookahead = lookahead_for_score(e.score);
  if (e.confidence < 3 && lookahead > 2)
    lookahead = 2;
  int l1_depth = (e.score <= 3) ? 1 : 2;
  if (l1_depth > lookahead) l1_depth = lookahead;

  int accepted = 0;
  for (int d = 1; d <= lookahead && accepted < 6; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target))
      break;
    if ((target >> 6) != (line >> 6) && !e.crossed_page)
      break;

    const bool to_l1 = d <= l1_depth;
    const int ti = find_track(target);
    if (ti >= 0) {
      if (to_l1 && !tracked[ti].l1_requested) {
        if (prefetch_line(target << 6, 1) == 0)
          break;
        ++accepted;
        tracked[ti].l1_requested = 1;
        tracked[ti].filled = 0;
        tracked[ti].owner_slot = static_cast<uint16_t>(slot);
        tracked[ti].owner_ip = ip;
        tracked[ti].stamp = operation_tick;
      }
      continue;
    }

    if (prefetch_line(target << 6, to_l1 ? 1 : 0) == 0)
      break;
    ++accepted;
    record_track(target, slot, ip, to_l1);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int old = find_track(evicted_addr >> 6);
    if (old >= 0) {
      if (tracked[old].filled && tracked[old].l1_requested)
        adjust_score(tracked[old], -2);
      tracked[old].valid = 0;
    }
  }

  const int ti = find_track(addr >> 6);
  if (ti >= 0) {
    if (prefetch && tracked[ti].l1_requested) {
      tracked[ti].filled = 1;
      tracked[ti].stamp = operation_tick;
    } else if (!prefetch) {
      tracked[ti].valid = 0;
    }
  }
}