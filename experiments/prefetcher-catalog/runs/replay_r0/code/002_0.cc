#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int TRACK_SETS = 128;
constexpr int TRACK_WAYS = 4;
constexpr int TRACK_ENTRIES = TRACK_SETS * TRACK_WAYS;
constexpr int MAX_STRIDE = 256;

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
  uint16_t owner_slot;
  uint8_t valid;
  uint8_t filled;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];
uint8_t track_replace[TRACK_SETS];

unsigned track_set(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 8) ^ (line >> 17)) % TRACK_SETS);
}

int find_track(uint64_t line) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    const int idx = static_cast<int>(base + way);
    if (tracked[idx].valid && tracked[idx].line == line)
      return idx;
  }
  return -1;
}

void record_track(uint64_t line, int owner_slot, uint64_t owner_ip) {
  const unsigned set = track_set(line);
  const unsigned base = set * TRACK_WAYS;
  int idx = -1;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    if (!tracked[base + way].valid) {
      idx = static_cast<int>(base + way);
      break;
    }
  }
  if (idx < 0) {
    idx = static_cast<int>(base + track_replace[set]);
    track_replace[set] = static_cast<uint8_t>((track_replace[set] + 1) % TRACK_WAYS);
  }
  tracked[idx].line = line;
  tracked[idx].owner_ip = owner_ip;
  tracked[idx].owner_slot = static_cast<uint16_t>(owner_slot);
  tracked[idx].filled = 0;
  tracked[idx].valid = 1;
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
  return true;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(tracked, 0, sizeof(tracked));
  memset(track_replace, 0, sizeof(track_replace));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    const int ti = find_track(line);
    if (ti >= 0) {
      adjust_score(tracked[ti], 2);
      tracked[ti].valid = 0;
    }
  }

  const int slot = static_cast<int>(ip % PC_ENTRIES);
  PcEntry &e = pc_table[slot];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.score = 8;
    e.crossed_page = 0;
    e.valid = 1;
    return;
  }

  const uint64_t previous_line = e.last_line;
  const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(previous_line);
  bool confirmed = false;

  if (delta != 0 && delta >= -MAX_STRIDE && delta <= MAX_STRIDE) {
    const int32_t stride = static_cast<int32_t>(delta);
    if (stride == e.stride && e.confidence != 0) {
      if (e.confidence < 3) ++e.confidence;
      confirmed = true;
      if ((line >> 6) != (previous_line >> 6))
        e.crossed_page = 1;
    } else {
      e.stride = stride;
      e.confidence = 1;
      e.crossed_page = 0;
    }
  } else if (delta != 0) {
    e.stride = 0;
    e.confidence = 0;
    e.crossed_page = 0;
  }
  e.last_line = line;

  if (!confirmed || e.confidence < 2)
    return;

  int degree = 1;
  if (e.score >= 13) degree = 4;
  else if (e.score >= 10) degree = 3;
  else if (e.score >= 6) degree = 2;

  for (int d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target)) break;
    if ((target >> 6) != (line >> 6) && !e.crossed_page) break;
    if (find_track(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    record_track(target, slot, ip);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int ti = find_track(evicted_addr >> 6);
    if (ti >= 0) {
      if (tracked[ti].filled)
        adjust_score(tracked[ti], -2);
      tracked[ti].valid = 0;
    }
  }

  const int ti = find_track(addr >> 6);
  if (ti >= 0) {
    if (prefetch)
      tracked[ti].filled = 1;
    else
      tracked[ti].valid = 0;
  }
}