#include "pf_api.h"

namespace {
constexpr size_t PC_ENTRIES = 256;
constexpr size_t TRANS_ENTRIES = 512;
constexpr size_t TRACK_ENTRIES = 384;
constexpr int MAX_DEGREE = 3;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t previous_delta;
  uint8_t useful;
  uint8_t wasted;
  bool valid;
  bool have_delta;
};

// A transition maps (PC, previous delta) to the next delta.
struct TransitionEntry {
  uint64_t tag;
  int64_t next_delta;
  uint8_t confidence;
  bool valid;
};

// state: 1 = request outstanding, 2 = prefetched line resident.
struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint16_t owner_slot;
  uint8_t state;
  bool valid;
};

PcEntry pc_table[PC_ENTRIES];
TransitionEntry transitions[TRANS_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

inline uint64_t transition_tag(uint64_t ip, int64_t delta) {
  return mix64(ip ^ mix64(static_cast<uint64_t>(delta) + 0x9e3779b97f4a7c15ULL));
}

inline size_t track_slot(uint64_t line) {
  return static_cast<size_t>(mix64(line) % TRACK_ENTRIES);
}

inline PcEntry* owner_entry(const TrackEntry& t) {
  if (t.owner_slot >= PC_ENTRIES)
    return nullptr;
  PcEntry& e = pc_table[t.owner_slot];
  return e.valid && e.tag == t.owner_ip ? &e : nullptr;
}

inline void record_use(PcEntry* e) {
  if (!e)
    return;
  if (e->useful < 15)
    ++e->useful;
  if (e->useful + e->wasted >= 15) {
    e->useful >>= 1;
    e->wasted >>= 1;
  }
}

inline void record_waste(PcEntry* e) {
  if (!e)
    return;
  if (e->wasted < 15)
    ++e->wasted;
  if (e->useful + e->wasted >= 15) {
    e->useful >>= 1;
    e->wasted >>= 1;
  }
}

inline void train_transition(uint64_t ip, int64_t previous, int64_t observed) {
  const uint64_t tag = transition_tag(ip, previous);
  TransitionEntry& t = transitions[static_cast<size_t>(tag & (TRANS_ENTRIES - 1))];
  if (!t.valid || t.tag != tag || t.next_delta != observed) {
    t.tag = tag;
    t.next_delta = observed;
    t.confidence = 1;
    t.valid = true;
  } else if (t.confidence < 3) {
    ++t.confidence;
  }
}

inline bool predict_delta(uint64_t ip, int64_t previous, int64_t& next, uint8_t& confidence) {
  const uint64_t tag = transition_tag(ip, previous);
  const TransitionEntry& t = transitions[static_cast<size_t>(tag & (TRANS_ENTRIES - 1))];
  if (!t.valid || t.tag != tag || t.confidence == 0)
    return false;
  next = t.next_delta;
  confidence = t.confidence;
  return true;
}

inline bool difference(uint64_t current, uint64_t previous, int64_t& d) {
  if (current >= previous) {
    const uint64_t amount = current - previous;
    if (amount > 0x7fffffffffffffffULL)
      return false;
    d = static_cast<int64_t>(amount);
  } else {
    const uint64_t amount = previous - current;
    if (amount > 0x7fffffffffffffffULL)
      return false;
    d = -static_cast<int64_t>(amount);
  }
  return true;
}

inline bool add_delta(uint64_t line, int64_t delta, uint64_t& result) {
  if (delta >= 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount)
      return false;
    result = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-(delta + 1)) + 1;
    if (line < amount)
      return false;
    result = line - amount;
  }
  return true;
}

inline int chosen_degree(const PcEntry& e) {
  if (e.wasted > e.useful + 1)
    return 1;
  if (e.useful >= 4 && e.useful >= 2 * e.wasted + 3)
    return MAX_DEGREE;
  if (e.useful >= 2 && e.useful >= e.wasted + 1)
    return 2;
  return 1;
}

inline void track_request(uint64_t line, uint64_t ip, size_t slot) {
  TrackEntry& t = tracked[track_slot(line)];
  t.line = line;
  t.owner_ip = ip;
  t.owner_slot = static_cast<uint16_t>(slot);
  t.state = 1;
  t.valid = true;
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(transitions, 0, sizeof(transitions));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  TrackEntry& demand_track = tracked[track_slot(line)];
  if (demand_track.valid && demand_track.line == line) {
    if (useful_prefetch)
      record_use(owner_entry(demand_track));
    demand_track.valid = false;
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
    return;
  }
  e.last_line = line;
  if (observed == 0)
    return;

  if (e.have_delta)
    train_transition(ip, e.previous_delta, observed);
  e.previous_delta = observed;
  e.have_delta = true;

  int degree = chosen_degree(e);
  uint64_t target = line;
  int64_t context = observed;
  for (int d = 0; d < degree; ++d) {
    int64_t predicted = 0;
    uint8_t confidence = 0;
    if (!predict_delta(ip, context, predicted, confidence) || predicted == 0)
      break;
    // Avoid extending a weakly learned prediction into a speculative chain.
    if (d > 0 && confidence < 2)
      break;
    if (!add_delta(target, predicted, target))
      break;

    TrackEntry& t = tracked[track_slot(target)];
    if (!(t.valid && t.line == target)) {
      if (prefetch_line(target << 6, 1) == 0)
        break;
      track_request(target, ip, slot);
    }
    context = predicted;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry& old = tracked[track_slot(evicted_line)];
    if (old.valid && old.line == evicted_line) {
      if (old.state == 2)
        record_waste(owner_entry(old));
      old.valid = false;
    }
  }

  const uint64_t line = addr >> 6;
  TrackEntry& t = tracked[track_slot(line)];
  if (t.valid && t.line == line) {
    if (prefetch)
      t.state = 2;
    else
      t.valid = false;
  }
}