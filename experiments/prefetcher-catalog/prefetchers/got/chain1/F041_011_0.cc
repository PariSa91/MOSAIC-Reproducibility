#include "pf_api.h"

namespace {
constexpr size_t PC_ENTRIES = 512;
constexpr size_t TRACK_SETS = 128;
constexpr size_t TRACK_WAYS = 4;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 6;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t last_delta;
  int64_t older_delta;
  uint16_t generation;
  int8_t feedback;
  uint8_t degree;
  uint8_t stride_confidence;
  uint8_t alternating_confidence;
  bool valid;
  bool have_delta;
};

// state: 1 = outstanding, 2 = prefetched line resident, 3 = demand beat fill.
struct TrackEntry {
  uint64_t line;
  uint16_t owner_slot;
  uint16_t owner_generation;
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
  if (t.owner_slot >= PC_ENTRIES) return nullptr;
  PcEntry& e = pc_table[t.owner_slot];
  return e.valid && e.generation == t.owner_generation ? &e : nullptr;
}

inline void apply_feedback(PcEntry* e, int amount) {
  if (!e) return;
  int score = static_cast<int>(e->feedback) + amount;
  if (score >= 4) {
    if (e->degree < MAX_DEGREE) ++e->degree;
    score -= 4;
  } else if (score <= -4) {
    if (e->degree > MIN_DEGREE) --e->degree;
    score += 4;
  }
  if (score > 7) score = 7;
  if (score < -7) score = -7;
  e->feedback = static_cast<int8_t>(score);
}

inline bool difference(uint64_t current, uint64_t previous, int64_t& d) {
  if (current >= previous) {
    const uint64_t amount = current - previous;
    if (amount > 0x7fffffffffffffffULL) return false;
    d = static_cast<int64_t>(amount);
  } else {
    const uint64_t amount = previous - current;
    if (amount > 0x7fffffffffffffffULL) return false;
    d = -static_cast<int64_t>(amount);
  }
  return true;
}

inline bool add_delta(uint64_t line, int64_t delta, uint64_t& result) {
  if (delta >= 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    result = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-(delta + 1)) + 1;
    if (line < amount) return false;
    result = line - amount;
  }
  return true;
}

inline void track_request(uint64_t line, size_t slot, uint16_t generation) {
  const size_t s = track_set(line);
  TrackEntry* set = tracked[s];
  size_t victim = TRACK_WAYS;
  for (size_t w = 0; w < TRACK_WAYS; ++w) {
    if (set[w].valid && set[w].line == line) return;
    if (!set[w].valid && victim == TRACK_WAYS) victim = w;
  }
  if (victim == TRACK_WAYS) {
    victim = track_replace[s] % TRACK_WAYS;
    track_replace[s] = static_cast<uint8_t>((victim + 1) % TRACK_WAYS);
  }
  set[victim].line = line;
  set[victim].owner_slot = static_cast<uint16_t>(slot);
  set[victim].owner_generation = generation;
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
    PcEntry* owner = owner_entry(*demand);
    if (useful_prefetch) {
      apply_feedback(owner, 1);
      demand->valid = false;
    } else if (demand->state == 1) {
      demand->state = 3;
    } else {
      demand->valid = false;
    }
  }

  const size_t slot = static_cast<size_t>(ip % PC_ENTRIES);
  PcEntry& e = pc_table[slot];
  if (!e.valid || e.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    if (generation == 0) generation = 1;
    memset(&e, 0, sizeof(e));
    e.generation = generation;
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    e.degree = 2;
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
  if (observed == 0) return;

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
    // For A,B,A,B, the next delta after the latest B is A.
    next_delta = previous_delta;
    use_alternating = true;
  } else {
    return;
  }

  uint64_t target = line;
  int64_t delta = next_delta;
  for (int d = 0; d < static_cast<int>(e.degree); ++d) {
    if (!add_delta(target, delta, target)) break;
    if ((target >> 6) != (line >> 6)) break;
    if (target > (UINT64_MAX >> 6)) break;

    if (!find_track(target)) {
      if (prefetch_line(target << 6, 1) == 0) break;
      track_request(target, slot, e.generation);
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
        apply_feedback(owner_entry(*old), -2);
      old->valid = false;
    }
  }

  TrackEntry* t = find_track(addr >> 6);
  if (!t) return;
  if (prefetch) {
    if (t->state == 3) {
      // A demand arrived first, so increase this PC's lookahead modestly.
      apply_feedback(owner_entry(*t), 2);
      t->valid = false;
    } else {
      t->state = 2;
    }
  } else {
    t->valid = false;
  }
}