#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int TRACK_BUCKETS = 128;
constexpr int TRACK_WAYS = 5;
constexpr int TRACK_ENTRIES = TRACK_BUCKETS * TRACK_WAYS;
constexpr int MAX_DEGREE = 4;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  uint8_t useful;
  uint8_t wasted;
  bool valid;
};

// state: 1 = request outstanding, 2 = prefetched line resident in L1.
struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint16_t owner_slot;
  uint8_t state;
  bool valid;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];
uint8_t bucket_next[TRACK_BUCKETS];

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

inline int bucket_start(uint64_t line) {
  return static_cast<int>(mix64(line) % TRACK_BUCKETS) * TRACK_WAYS;
}

inline TrackEntry* find_track(uint64_t line) {
  const int start = bucket_start(line);
  for (int i = 0; i < TRACK_WAYS; ++i) {
    TrackEntry& t = tracked[start + i];
    if (t.valid && t.line == line)
      return &t;
  }
  return nullptr;
}

inline TrackEntry& allocate_track(uint64_t line) {
  const int bucket = static_cast<int>(mix64(line) % TRACK_BUCKETS);
  const int start = bucket * TRACK_WAYS;
  for (int i = 0; i < TRACK_WAYS; ++i) {
    TrackEntry& t = tracked[start + i];
    if (!t.valid)
      return t;
  }
  TrackEntry& t = tracked[start + (bucket_next[bucket]++ % TRACK_WAYS)];
  t.valid = false;
  return t;
}

inline PcEntry* owner_entry(const TrackEntry& t) {
  if (t.owner_slot >= PC_ENTRIES)
    return nullptr;
  PcEntry& e = pc_table[t.owner_slot];
  return e.valid && e.tag == t.owner_ip ? &e : nullptr;
}

inline void decay_feedback(PcEntry& e) {
  if (static_cast<unsigned>(e.useful) + e.wasted >= 15) {
    e.useful >>= 1;
    e.wasted >>= 1;
  }
}

inline void record_use(PcEntry* e) {
  if (!e)
    return;
  if (e->useful < 15)
    ++e->useful;
  decay_feedback(*e);
}

inline void record_waste(PcEntry* e) {
  if (!e)
    return;
  if (e->wasted < 15)
    ++e->wasted;
  decay_feedback(*e);
}

inline int chosen_degree(const PcEntry& e) {
  if (e.wasted > e.useful + 1)
    return 1;
  if (e.useful >= 4 && e.useful >= 2 * e.wasted + 3)
    return MAX_DEGREE;
  if (e.useful >= 2 && e.useful >= e.wasted + 1)
    return 3;
  return 2;
}

inline bool get_stride(uint64_t current, uint64_t previous, int64_t& result) {
  // Reject implausibly large deltas before converting to a signed stride.
  constexpr uint64_t MAX_STRIDE = 1ULL << 30;
  if (current >= previous) {
    const uint64_t delta = current - previous;
    if (delta > MAX_STRIDE)
      return false;
    result = static_cast<int64_t>(delta);
  } else {
    const uint64_t delta = previous - current;
    if (delta > MAX_STRIDE)
      return false;
    result = -static_cast<int64_t>(delta);
  }
  return true;
}

inline bool add_stride(uint64_t line, int64_t stride, uint64_t& result) {
  if (stride > 0) {
    const uint64_t amount = static_cast<uint64_t>(stride);
    if (line > UINT64_MAX - amount)
      return false;
    result = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-stride);
    if (line < amount)
      return false;
    result = line - amount;
  }
  return true;
}

inline void track_request(uint64_t line, uint64_t ip, size_t slot) {
  TrackEntry* existing = find_track(line);
  TrackEntry& t = existing ? *existing : allocate_track(line);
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
  memset(bucket_next, 0, sizeof(bucket_next));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  TrackEntry* demand_track = find_track(line);
  if (demand_track) {
    if (useful_prefetch)
      record_use(owner_entry(*demand_track));
    demand_track->valid = false;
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
  if (!get_stride(line, e.last_line, observed)) {
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    return;
  }

  if (observed != 0) {
    if (observed == e.stride) {
      if (e.confidence < 3)
        ++e.confidence;
    } else {
      e.stride = observed;
      e.confidence = 1;
    }
  }
  e.last_line = line;

  if (e.confidence < 2 || e.stride == 0)
    return;

  const int degree = chosen_degree(e);
  uint64_t target = line;
  for (int d = 0; d < degree; ++d) {
    if (!add_stride(target, e.stride, target) || target > (UINT64_MAX >> 6))
      break;

    if (find_track(target))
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
    TrackEntry* old = find_track(evicted_addr >> 6);
    if (old) {
      if (old->state == 2)
        record_waste(owner_entry(*old));
      old->valid = false;
    }
  }

  TrackEntry* t = find_track(addr >> 6);
  if (!t)
    return;
  if (prefetch) {
    t->state = 2;
  } else {
    t->valid = false;
  }
}