#include "pf_api.h"

namespace {
constexpr size_t PC_ENTRIES = 1024;
constexpr size_t TRACK_SETS = 256;
constexpr size_t TRACK_WAYS = 4;
constexpr int MAX_DEGREE = 4;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t last_delta;
  int64_t older_delta;
  uint8_t stride_confidence;
  uint8_t alternating_confidence;
  uint8_t useful;
  uint8_t wasted;
  bool valid;
  bool have_delta;
};

// state: 1 = request outstanding, 2 = prefetched line resident,
//        3 = demand arrived before the prefetch fill.
struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint16_t owner_slot;
  uint8_t state;
  bool valid;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry tracked[TRACK_SETS][TRACK_WAYS];
uint8_t track_replace[TRACK_SETS];

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

inline size_t track_set(uint64_t line) {
  return static_cast<size_t>(mix64(line) % TRACK_SETS);
}

inline TrackEntry* find_track(uint64_t line) {
  TrackEntry* set = tracked[track_set(line)];
  for (size_t w = 0; w < TRACK_WAYS; ++w)
    if (set[w].valid && set[w].line == line)
      return &set[w];
  return nullptr;
}

inline PcEntry* owner_entry(const TrackEntry& t) {
  if (t.owner_slot >= PC_ENTRIES)
    return nullptr;
  PcEntry& e = pc_table[t.owner_slot];
  return e.valid && e.tag == t.owner_ip ? &e : nullptr;
}

inline void decay_feedback(PcEntry& e) {
  if (static_cast<unsigned>(e.useful) + e.wasted >= 24) {
    e.useful >>= 1;
    e.wasted >>= 1;
  }
}

inline void record_use(PcEntry* e) {
  if (!e) return;
  if (e->useful < 31) ++e->useful;
  decay_feedback(*e);
}

inline void record_waste(PcEntry* e) {
  if (!e) return;
  if (e->wasted < 31) ++e->wasted;
  decay_feedback(*e);
}

inline int chosen_degree(const PcEntry& e) {
  if (e.wasted >= e.useful + 3)
    return 1;
  if (e.useful >= 6 && e.useful >= 2 * e.wasted + 2)
    return MAX_DEGREE;
  if (e.useful >= 2 && e.useful >= e.wasted + 1)
    return 3;
  return 2;
}

inline bool difference(uint64_t current, uint64_t previous, int64_t& d) {
  if (current >= previous) {
    uint64_t amount = current - previous;
    if (amount > 0x7fffffffffffffffULL) return false;
    d = static_cast<int64_t>(amount);
  } else {
    uint64_t amount = previous - current;
    if (amount > 0x7fffffffffffffffULL) return false;
    d = -static_cast<int64_t>(amount);
  }
  return true;
}

inline bool add_delta(uint64_t line, int64_t delta, uint64_t& result) {
  if (delta >= 0) {
    uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    result = line + amount;
  } else {
    uint64_t amount = static_cast<uint64_t>(-(delta + 1)) + 1;
    if (line < amount) return false;
    result = line - amount;
  }
  return true;
}

inline void track_request(uint64_t line, uint64_t ip, size_t slot) {
  const size_t s = track_set(line);
  TrackEntry* set = tracked[s];
  for (size_t w = 0; w < TRACK_WAYS; ++w) {
    if (set[w].valid && set[w].line == line) return;
  }
  size_t victim = TRACK_WAYS;
  for (size_t w = 0; w < TRACK_WAYS; ++w) {
    if (!set[w].valid) {
      victim = w;
      break;
    }
  }
  if (victim == TRACK_WAYS) {
    victim = track_replace[s] % TRACK_WAYS;
    track_replace[s] = static_cast<uint8_t>((victim + 1) % TRACK_WAYS);
  }
  set[victim].line = line;
  set[victim].owner_ip = ip;
  set[victim].owner_slot = static_cast<uint16_t>(slot);
  set[victim].state = 1;
  set[victim].valid = true;
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(tracked, 0, sizeof(tracked));
  memset(track_replace, 0, sizeof(track_replace));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  TrackEntry* demand = find_track(line);
  if (demand) {
    if (useful_prefetch)
      record_use(owner_entry(*demand));
    // Keep an outstanding request marked until its late fill arrives.
    if (demand->state == 1)
      demand->state = 3;
    else
      demand->valid = false;
  }

  const size_t slot = static_cast<size_t>(ip % PC_ENTRIES);
  PcEntry& e = pc_table[slot];
  if (!e.valid || e.tag != ip) {
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    return;
  }

  int64_t observed = 0;
  if (!difference(line, e.last_line, observed)) {
    e.last_line = line;
    e.have_delta = false;
    e.stride_confidence = 0;
    e.alternating_confidence = 0;
    return;
  }
  e.last_line = line;
  if (observed == 0)
    return;

  if (!e.have_delta) {
    e.have_delta = true;
    e.last_delta = observed;
    e.older_delta = 0;
    e.stride_confidence = 1;
    e.alternating_confidence = 0;
    return;
  }

  const int64_t previous_delta = e.last_delta;
  const int64_t older_delta = e.older_delta;
  if (observed == previous_delta) {
    if (e.stride_confidence < 3) ++e.stride_confidence;
  } else {
    e.stride_confidence = 1;
  }

  if (observed == older_delta && observed != previous_delta) {
    if (e.alternating_confidence < 3) ++e.alternating_confidence;
  } else if (observed != previous_delta) {
    e.alternating_confidence = 0;
  }

  e.older_delta = previous_delta;
  e.last_delta = observed;

  int64_t next_delta = 0;
  bool use_alternating = false;
  if (e.stride_confidence >= 2) {
    next_delta = observed;
  } else if (e.alternating_confidence >= 2) {
    // In a repeating A,B,A,B sequence, the next delta after the latest A is B.
    next_delta = previous_delta;
    use_alternating = true;
  } else {
    return;
  }

  const int degree = chosen_degree(e);
  uint64_t target = line;
  int64_t delta = next_delta;
  for (int d = 0; d < degree; ++d) {
    if (!add_delta(target, delta, target)) break;
    // Do not assume physical adjacency across a 4 KiB page boundary.
    if ((target >> 6) != (line >> 6)) break;

    TrackEntry* existing = find_track(target);
    if (!existing) {
      if (prefetch_line(target << 6, 1) == 0) break;
      track_request(target, ip, slot);
    }

    if (use_alternating)
      delta = (delta == previous_delta) ? observed : previous_delta;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    TrackEntry* old = find_track(evicted_addr >> 6);
    if (old) {
      if (old->state == 2)
        record_waste(owner_entry(*old));
      old->valid = false;
    }
  }

  const uint64_t line = addr >> 6;
  TrackEntry* t = find_track(line);
  if (!t) return;
  if (prefetch) {
    if (t->state == 3)
      t->valid = false;
    else
      t->state = 2;
  } else {
    t->valid = false;
  }
}