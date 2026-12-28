#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int TRACK_ENTRIES = 512;
constexpr int TRACK_SETS = TRACK_ENTRIES / 2;
constexpr int MAX_STRIDE = 256;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  uint8_t score;
  uint8_t crossed_page;
  bool valid;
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
  const unsigned set = track_set(line);
  const int base = static_cast<int>(set * 2);
  for (int way = 0; way < 2; ++way) {
    const int idx = base + way;
    if (tracked[idx].valid && tracked[idx].line == line)
      return idx;
  }
  return -1;
}

void record_track(uint64_t line, int owner_slot, uint64_t owner_ip) {
  const unsigned set = track_set(line);
  const int base = static_cast<int>(set * 2);
  int idx = -1;
  for (int way = 0; way < 2; ++way) {
    if (!tracked[base + way].valid) {
      idx = base + way;
      break;
    }
  }
  if (idx < 0) {
    idx = base + (track_replace[set] & 1);
    track_replace[set] ^= 1;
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

bool make_target(uint64_t line, int64_t stride, int degree, uint64_t &target) {
  const int64_t delta = stride * static_cast<int64_t>(degree);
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
  const int slot = static_cast<int>(ip % PC_ENTRIES);

  if (useful_prefetch) {
    const int ti = find_track(line);
    if (ti >= 0) {
      adjust_score(tracked[ti], 2);
      tracked[ti].valid = 0;
    }
  }

  PcEntry &e = pc_table[slot];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.score = 8;
    e.crossed_page = 0;
    e.valid = true;
    return;
  }

  const uint64_t previous_line = e.last_line;
  const int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(previous_line);
  bool confirmed = false;

  if (stride != 0 && stride >= -MAX_STRIDE && stride <= MAX_STRIDE) {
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
  } else if (stride != 0) {
    e.stride = 0;
    e.confidence = 0;
    e.crossed_page = 0;
  }
  e.last_line = line;

  if (!confirmed || e.confidence < 2)
    return;

  int degree = 3;
  if (e.score >= 12) degree = 4;
  else if (e.score < 3) degree = 1;
  else if (e.score < 6) degree = 2;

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

  const uint64_t line = addr >> 6;
  const int ti = find_track(line);
  if (ti >= 0) {
    if (prefetch)
      tracked[ti].filled = 1;
    else
      tracked[ti].valid = 0;
  }
}