#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int DELTA_ENTRIES = 4;
constexpr int TRACK_SETS = 256;
constexpr int TRACK_WAYS = 4;
constexpr uint32_t TRACK_LIFETIME = 512;
constexpr int MAX_STRIDE = 256;

struct DeltaEntry {
  int32_t first;
  int32_t second;
  int32_t next;
  uint8_t confidence;
  uint8_t valid;
};

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int32_t delta_older;
  int32_t delta_recent;
  DeltaEntry delta[DELTA_ENTRIES];
  uint8_t stride_confidence;
  uint8_t delta_count;
  uint8_t history_count;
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

void adjust_score(const TrackEntry &t, int amount) {
  const int slot = static_cast<int>(t.owner_slot);
  if (slot < 0 || slot >= PC_ENTRIES)
    return;
  PcEntry &e = pc_table[slot];
  if (!e.valid || e.tag != t.owner_ip)
    return;
  int score = static_cast<int>(e.score) + amount;
  if (score < 0) score = 0;
  if (score > 15) score = 15;
  e.score = static_cast<uint8_t>(score);
}

void record_track(uint64_t line, int owner_slot, uint64_t owner_ip, bool l1_requested) {
  const unsigned set = track_set(line);
  const unsigned base = set * TRACK_WAYS;
  int idx = -1;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    const int candidate = static_cast<int>(base + static_cast<unsigned>(way));
    if (!tracked[candidate].valid) {
      idx = candidate;
      break;
    }
  }
  if (idx < 0) {
    idx = static_cast<int>(base + track_replace[set]);
    track_replace[set] = static_cast<uint8_t>((track_replace[set] + 1) % TRACK_WAYS);
  }
  TrackEntry &t = tracked[idx];
  t.line = line;
  t.owner_ip = owner_ip;
  t.owner_slot = static_cast<uint16_t>(owner_slot);
  t.stamp = operation_tick;
  t.l1_requested = static_cast<uint8_t>(l1_requested);
  t.filled = 0;
  t.valid = 1;
}

bool get_delta(uint64_t current, uint64_t previous, int32_t &delta) {
  if (current > previous) {
    const uint64_t diff = current - previous;
    if (diff == 0 || diff > static_cast<uint64_t>(MAX_STRIDE)) return false;
    delta = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = previous - current;
    if (diff == 0 || diff > static_cast<uint64_t>(MAX_STRIDE)) return false;
    delta = -static_cast<int32_t>(diff);
  }
  return true;
}

bool make_target(uint64_t line, int32_t delta, uint64_t &target) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (line < amount) return false;
    target = line - amount;
  }
  return target <= (UINT64_MAX >> 6);
}

DeltaEntry *find_delta(PcEntry &e, int32_t first, int32_t second) {
  for (int i = 0; i < DELTA_ENTRIES; ++i) {
    DeltaEntry &d = e.delta[i];
    if (d.valid && d.first == first && d.second == second)
      return &d;
  }
  return nullptr;
}

void train_delta(PcEntry &e, int32_t first, int32_t second, int32_t outcome) {
  DeltaEntry *d = find_delta(e, first, second);
  if (d != nullptr) {
    if (d->next == outcome) {
      if (d->confidence < 3) ++d->confidence;
    } else {
      d->next = outcome;
      d->confidence = 1;
    }
    return;
  }

  int victim = -1;
  for (int i = 0; i < DELTA_ENTRIES; ++i) {
    if (!e.delta[i].valid) {
      victim = i;
      break;
    }
  }
  if (victim < 0) {
    victim = 0;
    for (int i = 1; i < DELTA_ENTRIES; ++i) {
      if (e.delta[i].confidence < e.delta[victim].confidence)
        victim = i;
    }
  }
  DeltaEntry &entry = e.delta[victim];
  entry.first = first;
  entry.second = second;
  entry.next = outcome;
  entry.confidence = 1;
  entry.valid = 1;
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
    memset(&e, 0, sizeof(e));
    e.tag = ip;
    e.last_line = line;
    e.score = 7;
    e.valid = 1;
    return;
  }

  const uint64_t previous_line = e.last_line;
  int32_t observed = 0;
  bool valid_delta = get_delta(line, previous_line, observed);
  bool stride_confirmed = false;

  if (valid_delta) {
    if (e.stride_confidence != 0 && observed == e.stride) {
      if (e.stride_confidence < 3) ++e.stride_confidence;
      stride_confirmed = true;
    } else {
      e.stride = observed;
      e.stride_confidence = 1;
    }

    if (e.history_count >= 2)
      train_delta(e, e.delta_older, e.delta_recent, observed);
    if (e.history_count == 0) {
      e.delta_recent = observed;
      e.history_count = 1;
    } else if (e.history_count == 1) {
      e.delta_older = e.delta_recent;
      e.delta_recent = observed;
      e.history_count = 2;
    } else {
      e.delta_older = e.delta_recent;
      e.delta_recent = observed;
    }
    if ((line >> 6) != (previous_line >> 6))
      e.crossed_page = 1;
  } else if (line != previous_line) {
    e.stride = 0;
    e.stride_confidence = 0;
    e.history_count = 0;
    e.delta_count = 0;
  }
  e.last_line = line;

  if ((!stride_confirmed || e.stride_confidence < 2) && e.history_count < 2)
    return;

  // Prefer a stable stride; otherwise use the learned two-delta context.
  bool use_stride = stride_confirmed && e.stride_confidence >= 2;
  int32_t context_a = e.delta_older;
  int32_t context_b = e.delta_recent;
  DeltaEntry *first_prediction = (e.history_count >= 2)
      ? find_delta(e, context_a, context_b) : nullptr;
  if (!use_stride && (first_prediction == nullptr || first_prediction->confidence < 2))
    return;

  int lookahead = lookahead_for_score(e.score);
  if (use_stride && e.stride_confidence < 3 && lookahead > 2)
    lookahead = 2;
  if (!use_stride && first_prediction != nullptr && first_prediction->confidence < 3 && lookahead > 2)
    lookahead = 2;

  uint64_t predicted_line = line;
  int accepted = 0;
  for (int d = 1; d <= lookahead && accepted < 6; ++d) {
    int32_t step = 0;
    if (use_stride) {
      step = e.stride;
    } else {
      DeltaEntry *prediction = find_delta(e, context_a, context_b);
      if (prediction == nullptr || prediction->confidence < 2)
        break;
      step = prediction->next;
      context_a = context_b;
      context_b = step;
    }

    uint64_t target;
    if (!make_target(predicted_line, step, target))
      break;
    if ((target >> 6) != (predicted_line >> 6) && !e.crossed_page)
      break;
    predicted_line = target;

    const bool to_l1 = d <= 2;
    int ti = find_track(target);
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