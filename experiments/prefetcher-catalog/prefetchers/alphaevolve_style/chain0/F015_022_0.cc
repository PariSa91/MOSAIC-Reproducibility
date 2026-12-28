#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 192;
constexpr int PATTERNS_PER_PC = 4;
constexpr int TRACK_SETS = 96;
constexpr int TRACK_WAYS = 4;
constexpr uint32_t TRACK_LIFETIME = 1536;
constexpr int MAX_STEP = 256;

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
  uint64_t page_tag;
  uint64_t page_mask;
  uint64_t last_footprint;
  int32_t stride;
  int16_t older_delta;
  int16_t recent_delta;
  DeltaPattern pattern[PATTERNS_PER_PC];
  uint8_t stride_confidence;
  uint8_t history_count;
  uint8_t utility;
  uint8_t cross_up;
  uint8_t cross_down;
  uint8_t footprint_repeats;
  uint8_t page_valid;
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

void adjust_utility(const TrackEntry &t, int amount) {
  const unsigned slot = t.owner_slot;
  if (slot >= PC_ENTRIES)
    return;
  PcEntry &e = pc_table[slot];
  if (!e.valid || e.tag != t.owner_ip)
    return;
  int value = static_cast<int>(e.utility) + amount;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  e.utility = static_cast<uint8_t>(value);
}

void record_track(uint64_t line, int slot, uint64_t ip, bool l1) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  int victim = -1;
  uint32_t oldest_age = 0;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    const int idx = static_cast<int>(base + static_cast<unsigned>(way));
    TrackEntry &t = tracked[idx];
    if (t.valid && static_cast<uint32_t>(operation_tick - t.stamp) > TRACK_LIFETIME)
      t.valid = 0;
    if (!t.valid) {
      victim = idx;
      break;
    }
    const uint32_t age = static_cast<uint32_t>(operation_tick - t.stamp);
    if (victim < 0 || age > oldest_age) {
      victim = idx;
      oldest_age = age;
    }
  }
  if (victim < 0) {
    victim = static_cast<int>(base + replace_way[base / TRACK_WAYS]);
    replace_way[base / TRACK_WAYS] = static_cast<uint8_t>((replace_way[base / TRACK_WAYS] + 1) % TRACK_WAYS);
  }
  TrackEntry &t = tracked[victim];
  t.line = line;
  t.owner_ip = ip;
  t.owner_slot = static_cast<uint16_t>(slot);
  t.stamp = operation_tick;
  t.valid = 1;
  t.l1_requested = static_cast<uint8_t>(l1);
  t.filled = 0;
}

bool get_delta(uint64_t current, uint64_t previous, int32_t &delta) {
  if (current > previous) {
    const uint64_t diff = current - previous;
    if (diff == 0 || diff > MAX_STEP)
      return false;
    delta = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = previous - current;
    if (diff == 0 || diff > MAX_STEP)
      return false;
    delta = -static_cast<int32_t>(diff);
  }
  return true;
}

bool make_target(uint64_t line, int32_t step, uint64_t &target) {
  if (step > 0) {
    const uint64_t amount = static_cast<uint64_t>(step);
    if (line > UINT64_MAX - amount)
      return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(step));
    if (line < amount)
      return false;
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
      if (p->confidence < 3)
        ++p->confidence;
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
      if (e.pattern[i].confidence < e.pattern[victim].confidence)
        victim = i;
  }
  DeltaPattern &replacement = e.pattern[victim];
  replacement.first = static_cast<int16_t>(first);
  replacement.second = static_cast<int16_t>(second);
  replacement.next = static_cast<int16_t>(outcome);
  replacement.confidence = 1;
  replacement.valid = 1;
}

int horizon_for_utility(uint8_t utility) {
  if (utility <= 2) return 1;
  if (utility <= 5) return 2;
  if (utility <= 9) return 3;
  if (utility <= 12) return 4;
  return 6;
}

bool crossing_allowed(const PcEntry &e, uint64_t from, uint64_t to) {
  if ((from >> 6) == (to >> 6))
    return true;
  return to > from ? e.cross_up != 0 : e.cross_down != 0;
}

// Returns false only when the hardware refuses a new request.
bool issue_prefetch(uint64_t target, bool to_l1, int slot, uint64_t ip) {
  const int ti = find_track(target);
  if (ti >= 0) {
    TrackEntry &t = tracked[ti];
    if (to_l1 && !t.l1_requested) {
      if (prefetch_line(target << 6, 1) == 0)
        return false;
      t.l1_requested = 1;
      t.filled = 0;
      t.owner_slot = static_cast<uint16_t>(slot);
      t.owner_ip = ip;
      t.stamp = operation_tick;
    }
    return true;
  }
  if (prefetch_line(target << 6, to_l1 ? 1 : 0) == 0)
    return false;
  record_track(target, slot, ip, to_l1);
  return true;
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
  const uint64_t page = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63);

  const int used_idx = find_track(line);
  if (used_idx >= 0) {
    const TrackEntry used = tracked[used_idx];
    if (useful_prefetch && used.l1_requested)
      adjust_utility(used, 2);
    tracked[used_idx].valid = 0;
  }

  const int slot = static_cast<int>(ip % PC_ENTRIES);
  PcEntry &e = pc_table[slot];
  if (!e.valid || e.tag != ip) {
    memset(&e, 0, sizeof(e));
    e.tag = ip;
    e.last_line = line;
    e.page_tag = page;
    e.page_mask = UINT64_C(1) << offset;
    e.page_valid = 1;
    e.utility = 7;
    e.valid = 1;
    return;
  }

  bool entered_new_page = false;
  if (!e.page_valid) {
    e.page_tag = page;
    e.page_mask = UINT64_C(1) << offset;
    e.page_valid = 1;
  } else if (e.page_tag != page) {
    entered_new_page = true;
    if (e.page_mask != 0) {
      if (e.page_mask == e.last_footprint) {
        if (e.footprint_repeats < 3)
          ++e.footprint_repeats;
      } else {
        e.last_footprint = e.page_mask;
        e.footprint_repeats = 1;
      }
    }
    e.page_tag = page;
    e.page_mask = UINT64_C(1) << offset;
  } else {
    e.page_mask |= UINT64_C(1) << offset;
  }

  const uint64_t previous_line = e.last_line;
  int32_t observed = 0;
  const bool valid_delta = get_delta(line, previous_line, observed);
  if (valid_delta) {
    if (e.stride_confidence != 0 && observed == e.stride) {
      if (e.stride_confidence < 3)
        ++e.stride_confidence;
      if (line > previous_line && (line >> 6) != (previous_line >> 6))
        e.cross_up = 1;
      if (line < previous_line && (line >> 6) != (previous_line >> 6))
        e.cross_down = 1;
    } else {
      e.stride = observed;
      e.stride_confidence = 1;
      e.cross_up = 0;
      e.cross_down = 0;
    }

    if (e.history_count >= 2)
      train_pattern(e, e.older_delta, e.recent_delta, observed);
    if (e.history_count == 0) {
      e.recent_delta = static_cast<int16_t>(observed);
      e.history_count = 1;
    } else {
      e.older_delta = e.recent_delta;
      e.recent_delta = static_cast<int16_t>(observed);
      if (e.history_count < 2)
        ++e.history_count;
    }
  } else if (line != previous_line) {
    e.stride = 0;
    e.stride_confidence = 0;
    e.history_count = 0;
    e.cross_up = 0;
    e.cross_down = 0;
  }
  e.last_line = line;

  const bool stride_ready = valid_delta && e.stride_confidence >= 2;
  DeltaPattern *initial = e.history_count >= 2
      ? find_pattern(e, e.older_delta, e.recent_delta) : nullptr;
  const bool pattern_ready = initial != nullptr && initial->confidence >= 2;
  const bool use_pattern = pattern_ready &&
      (!stride_ready || initial->confidence > e.stride_confidence);
  const bool use_stride = stride_ready && !use_pattern;
  const uint8_t confidence = use_pattern ? initial->confidence : e.stride_confidence;

  int accepted = 0;
  if (use_pattern || use_stride) {
    int horizon = horizon_for_utility(e.utility);
    if (confidence < 3 && horizon > 2)
      horizon = 2;
    int l1_depth = e.utility >= 8 ? 2 : 1;
    if (l1_depth > horizon)
      l1_depth = horizon;

    uint64_t predicted = line;
    int32_t older = e.older_delta;
    int32_t recent = e.recent_delta;
    for (int distance = 1; distance <= horizon && accepted < 6; ++distance) {
      int32_t step;
      if (!use_pattern) {
        step = e.stride;
      } else {
        DeltaPattern *p = find_pattern(e, older, recent);
        if (p == nullptr || p->confidence < 2)
          break;
        step = p->next;
      }

      uint64_t target;
      if (!make_target(predicted, step, target) || !crossing_allowed(e, predicted, target))
        break;
      predicted = target;
      if (use_pattern) {
        older = recent;
        recent = step;
      }
      if (!issue_prefetch(target, distance <= l1_depth, slot, ip))
        break;
      ++accepted;
    }
  }

  // Reuse a completed page footprint when this PC enters another physical page.
  if (entered_new_page && e.footprint_repeats >= 2 && accepted < 6) {
    const uint64_t candidates = e.last_footprint & ~e.page_mask;
    int ordinal = 0;
    for (unsigned bit = 0; bit < 64 && accepted < 6; ++bit) {
      if ((candidates & (UINT64_C(1) << bit)) == 0)
        continue;
      const uint64_t target = (page << 6) | bit;
      if (target > (UINT64_MAX >> 6))
        continue;
      const bool to_l1 = ordinal < 2;
      ++ordinal;
      if (!issue_prefetch(target, to_l1, slot, ip))
        break;
      ++accepted;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int old = find_track(evicted_addr >> 6);
    if (old >= 0) {
      if (tracked[old].filled && tracked[old].l1_requested)
        adjust_utility(tracked[old], -2);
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