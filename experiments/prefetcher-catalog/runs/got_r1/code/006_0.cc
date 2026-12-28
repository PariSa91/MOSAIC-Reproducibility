#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int TRACK_ENTRIES = 512;
constexpr int MAX_DEGREE = 4;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  int64_t prev_stride;
  uint8_t confidence;
  uint8_t useful;
  uint8_t wasted;
  uint8_t alternating;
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
TrackEntry tracked[TRACK_ENTRIES];

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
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

inline void decay_feedback(PcEntry& e) {
  if (static_cast<unsigned>(e.useful) + e.wasted >= 24) {
    e.useful >>= 1;
    e.wasted >>= 1;
  }
}

inline void record_use(PcEntry* e) {
  if (!e)
    return;
  if (e->useful < 31)
    ++e->useful;
  decay_feedback(*e);
}

inline void record_waste(PcEntry* e) {
  if (!e)
    return;
  if (e->wasted < 31)
    ++e->wasted;
  decay_feedback(*e);
}

inline int chosen_degree(const PcEntry& e) {
  if (e.wasted > e.useful + 1)
    return 1;
  if (e.useful >= 5 && e.useful >= 2 * e.wasted + 4)
    return MAX_DEGREE;
  if (e.useful >= 2 && e.useful >= e.wasted + 2)
    return 3;
  return 2;
}

inline bool difference(uint64_t current, uint64_t previous, int64_t& d) {
  const uint64_t max_signed = 0x7fffffffffffffffULL;
  if (current >= previous) {
    const uint64_t amount = current - previous;
    if (amount > max_signed)
      return false;
    d = static_cast<int64_t>(amount);
  } else {
    const uint64_t amount = previous - current;
    if (amount > max_signed)
      return false;
    d = -static_cast<int64_t>(amount);
  }
  return true;
}

inline bool add_stride(uint64_t line, int64_t stride, uint64_t& result) {
  if (stride >= 0) {
    const uint64_t amount = static_cast<uint64_t>(stride);
    if (line > UINT64_MAX - amount)
      return false;
    result = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-(stride + 1)) + 1;
    if (line < amount)
      return false;
    result = line - amount;
  }
  return true;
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
    e.stride = 0;
    e.prev_stride = 0;
    e.confidence = 0;
    e.alternating = 0;
    return;
  }

  if (observed == 0) {
    e.stride = 0;
    e.prev_stride = 0;
    e.confidence = 0;
    e.alternating = 0;
    e.last_line = line;
    return;
  }

  if (e.alternating) {
    // In a two-delta cycle, prev_stride is the next expected delta.
    if (observed == e.prev_stride && observed != e.stride) {
      if (e.confidence < 3)
        ++e.confidence;
      e.prev_stride = e.stride;
      e.stride = observed;
    } else if (observed == e.stride) {
      e.alternating = 0;
      e.prev_stride = e.stride;
      e.confidence = 1;
    } else {
      e.alternating = 0;
      e.prev_stride = e.stride;
      e.stride = observed;
      e.confidence = 1;
    }
  } else if (observed == e.stride) {
    if (e.confidence < 3)
      ++e.confidence;
  } else if (e.prev_stride != e.stride && observed == e.prev_stride) {
    // The last three deltas establish a repeating two-stride sequence.
    e.alternating = 1;
    e.confidence = 2;
    e.prev_stride = e.stride;
    e.stride = observed;
  } else {
    e.prev_stride = e.stride;
    e.stride = observed;
    e.confidence = 1;
  }
  e.last_line = line;

  if (e.confidence < 2 || e.stride == 0)
    return;

  const int degree = chosen_degree(e);
  uint64_t target = line;
  for (int d = 1; d <= degree; ++d) {
    int64_t step = e.stride;
    if (e.alternating)
      step = (d & 1) ? e.prev_stride : e.stride;
    if (step == 0 || !add_stride(target, step, target))
      break;
    if (target > (UINT64_MAX >> 6))
      break;

    TrackEntry& t = tracked[track_slot(target)];
    if (t.valid && t.line == target)
      continue;

    if (prefetch_line(target << 6, 1) == 0)
      break;
    track_request(target, ip, slot);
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
  if (prefetch) {
    if (t.valid && t.line == line)
      t.state = 2;
  } else if (t.valid && t.line == line) {
    t.valid = false;
  }
}