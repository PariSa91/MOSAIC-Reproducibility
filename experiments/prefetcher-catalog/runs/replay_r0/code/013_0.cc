#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 256;
constexpr int PATTERNS_PER_PC = 4;
constexpr int TRACK_SETS = 128;
constexpr int TRACK_WAYS = 4;
constexpr uint32_t TRACK_LIFETIME = 2048;
constexpr int MAX_STEP = 256;

enum Model : uint8_t { STRIDE_MODEL = 1, CONTEXT_MODEL = 2 };

struct DeltaPattern {
  int16_t first;
  int16_t second;
  int16_t next;
  uint8_t confidence;
  uint8_t valid;
};

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int16_t older_delta;
  int16_t recent_delta;
  DeltaPattern pattern[PATTERNS_PER_PC];
  uint8_t stride_confidence;
  uint8_t history_count;
  uint8_t stride_score;
  uint8_t context_score;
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
  uint8_t model;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry tracked[TRACK_SETS * TRACK_WAYS];
uint8_t replace_way[TRACK_SETS];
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
  const unsigned slot = t.owner_slot;
  if (slot >= PC_ENTRIES)
    return;
  PcEntry &e = pc_table[slot];
  if (!e.valid || e.tag != t.owner_ip)
    return;
  uint8_t *score = (t.model == CONTEXT_MODEL) ? &e.context_score : &e.stride_score;
  int value = static_cast<int>(*score) + delta;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  *score = static_cast<uint8_t>(value);
}

void record_track(uint64_t line, int owner_slot, uint64_t owner_ip,
                  bool l1_requested, Model model) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  int idx = -1;
  uint32_t oldest_age = 0;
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
    if (idx < 0 || age > oldest_age) {
      idx = candidate;
      oldest_age = age;
    }
  }
  if (idx < 0) {
    idx = static_cast<int>(base + replace_way[base / TRACK_WAYS]);
    replace_way[base / TRACK_WAYS] = static_cast<uint8_t>((replace_way[base / TRACK_WAYS] + 1) % TRACK_WAYS);
  }
  TrackEntry &t = tracked[idx];
  t.line = line;
  t.owner_ip = owner_ip;
  t.owner_slot = static_cast<uint16_t>(owner_slot);
  t.stamp = operation_tick;
  t.l1_requested = static_cast<uint8_t>(l1_requested);
  t.filled = 0;
  t.model = static_cast<uint8_t>(model);
  t.valid = 1;
}

bool get_delta(uint64_t current, uint64_t previous, int32_t &delta) {
  if (current > previous) {
    const uint64_t diff = current - previous;
    if (diff == 0 || diff > MAX_STEP) return false;
    delta = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = previous - current;
    if (diff == 0 || diff > MAX_STEP) return false;
    delta = -static_cast<int32_t>(diff);
  }
  return true;
}

bool make_target(uint64_t line, int32_t step, uint64_t &target) {
  if (step > 0) {
    const uint64_t amount = static_cast<uint64_t>(step);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(step));
    if (line < amount) return false;
    target = line - amount;
  }
  return target <= (UINT64_MAX >> 6);
}

DeltaPattern *find_pattern(PcEntry &e, int32_t first, int32_t second) {
  for (int i = 0; i < PATTERNS_PER_PC; ++i) {
    DeltaPattern &p = e.pattern[i];
    if (p.valid && p.first == first && p.second == second)
      return &p;
  }
  return nullptr;
}

void train_pattern(PcEntry &e, int32_t first, int32_t second, int32_t outcome) {
  DeltaPattern *p = find_pattern(e, first, second);
  if (p != nullptr) {
    if (p->next == outcome) {
      if (p->confidence < 3) ++p->confidence;
    } else {
      p->next = static_cast<int16_t>(outcome);
      p->confidence = 1;
    }
    return;
  }

  int victim = -1;
  for (int i = 0; i < PATTERNS_PER_PC; ++i) {
    if (!e.pattern[i].valid) {
      victim = i;
      break;
    }
  }
  if (victim < 0) {
    victim = 0;
    for (int i = 1; i < PATTERNS_PER_PC; ++i)
      if (e.pattern[i].confidence < e.pattern[victim].confidence) victim = i;
  }
  DeltaPattern &pnew = e.pattern[victim];
  pnew.first = static_cast<int16_t>(first);
  pnew.second = static_cast<int16_t>(second);
  pnew.next = static_cast<int16_t>(outcome);
  pnew.confidence = 1;
  pnew.valid = 1;
}

int horizon_for_score(uint8_t score) {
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
  memset(replace_way, 0, sizeof(replace_way));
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
    memset(&e, 0, sizeof(e));
    e.tag = ip;
    e.last_line = line;
    e.stride_score = 7;
    e.context_score = 7;
    e.valid = 1;
    return;
  }

  const uint64_t previous_line = e.last_line;
  int32_t observed = 0;
  const bool valid_delta = get_delta(line, previous_line, observed);
  if (valid_delta) {
    if ((line >> 6) != (previous_line >> 6))
      e.crossed_page = 1;

    if (e.stride_confidence != 0 && observed == e.stride) {
      if (e.stride_confidence < 3) ++e.stride_confidence;
    } else {
      e.stride = observed;
      e.stride_confidence = 1;
    }

    if (e.history_count >= 2)
      train_pattern(e, e.older_delta, e.recent_delta, observed);
    if (e.history_count == 0) {
      e.recent_delta = static_cast<int16_t>(observed);
      e.history_count = 1;
    } else {
      e.older_delta = e.recent_delta;
      e.recent_delta = static_cast<int16_t>(observed);
      if (e.history_count < 2) ++e.history_count;
    }
  } else if (line != previous_line) {
    e.stride = 0;
    e.stride_confidence = 0;
    e.history_count = 0;
  }
  e.last_line = line;

  const bool stride_ready = valid_delta && e.stride_confidence >= 2;
  DeltaPattern *initial_pattern = e.history_count >= 2
      ? find_pattern(e, e.older_delta, e.recent_delta) : nullptr;
  const bool context_ready = initial_pattern != nullptr && initial_pattern->confidence >= 2;
  if (!stride_ready && !context_ready)
    return;

  Model model;
  if (context_ready && (!stride_ready ||
      (initial_pattern->confidence >= 3 && e.context_score > e.stride_score + 1)))
    model = CONTEXT_MODEL;
  else
    model = STRIDE_MODEL;

  const uint8_t score = (model == CONTEXT_MODEL) ? e.context_score : e.stride_score;
  int horizon = horizon_for_score(score);
  if (model == STRIDE_MODEL && e.stride_confidence < 3 && horizon > 2)
    horizon = 2;
  if (model == CONTEXT_MODEL && initial_pattern->confidence < 3 && horizon > 2)
    horizon = 2;
  int l1_depth = score <= 3 ? 1 : 2;
  if (l1_depth > horizon) l1_depth = horizon;

  uint64_t predicted_line = line;
  int32_t older = e.older_delta;
  int32_t recent = e.recent_delta;
  int accepted = 0;
  for (int d = 1; d <= horizon && accepted < 6; ++d) {
    int32_t step;
    if (model == STRIDE_MODEL) {
      step = e.stride;
    } else {
      DeltaPattern *p = find_pattern(e, older, recent);
      if (p == nullptr || p->confidence < 2)
        break;
      step = p->next;
    }

    uint64_t target;
    if (!make_target(predicted_line, step, target))
      break;
    if ((target >> 6) != (line >> 6) && !e.crossed_page)
      break;
    predicted_line = target;
    if (model == CONTEXT_MODEL) {
      older = recent;
      recent = step;
    }

    const bool to_l1 = d <= l1_depth;
    const int ti = find_track(target);
    if (ti >= 0) {
      TrackEntry &t = tracked[ti];
      if (to_l1 && !t.l1_requested) {
        if (prefetch_line(target << 6, 1) == 0)
          break;
        ++accepted;
        t.l1_requested = 1;
        t.filled = 0;
        t.owner_slot = static_cast<uint16_t>(slot);
        t.owner_ip = ip;
        t.model = static_cast<uint8_t>(model);
        t.stamp = operation_tick;
      }
      continue;
    }

    if (prefetch_line(target << 6, to_l1 ? 1 : 0) == 0)
      break;
    ++accepted;
    record_track(target, slot, ip, to_l1, model);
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