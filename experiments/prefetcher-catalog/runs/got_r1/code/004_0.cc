#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int MODEL_ENTRIES = 512;
constexpr int TRACK_ENTRIES = 256;
constexpr int MAX_CHAIN = 3;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t prev1;
  int32_t prev2;
  uint8_t hist_count;
  bool valid;
};

struct ModelEntry {
  uint64_t ip;
  int32_t d1;
  int32_t d2;
  int32_t predicted;
  uint8_t confidence;
  bool valid;
};

// state: 1 = request outstanding, 2 = prefetched line resident.
struct TrackEntry {
  uint64_t line;
  uint8_t state;
  bool valid;
};

PcEntry pc_table[PC_ENTRIES];
ModelEntry model[MODEL_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

inline size_t model_slot(uint64_t ip, int32_t d1, int32_t d2) {
  uint64_t x = mix64(ip);
  x ^= mix64(static_cast<uint32_t>(d1) + 0x9e3779b97f4a7c15ULL);
  x ^= mix64(static_cast<uint32_t>(d2) + 0x243f6a8885a308d3ULL);
  return static_cast<size_t>(mix64(x) % MODEL_ENTRIES);
}

inline ModelEntry* find_model(uint64_t ip, int32_t d1, int32_t d2) {
  ModelEntry& e = model[model_slot(ip, d1, d2)];
  if (e.valid && e.ip == ip && e.d1 == d1 && e.d2 == d2)
    return &e;
  return nullptr;
}

void train_model(uint64_t ip, int32_t d1, int32_t d2, int32_t next) {
  ModelEntry& e = model[model_slot(ip, d1, d2)];
  if (!e.valid || e.ip != ip || e.d1 != d1 || e.d2 != d2) {
    e.ip = ip;
    e.d1 = d1;
    e.d2 = d2;
    e.predicted = next;
    e.confidence = 1;
    e.valid = true;
    return;
  }
  if (e.predicted == next) {
    if (e.confidence < 3)
      ++e.confidence;
  } else if (e.confidence > 1) {
    --e.confidence;
  } else {
    e.predicted = next;
    e.confidence = 1;
  }
}

inline size_t track_slot(uint64_t line) {
  return static_cast<size_t>(mix64(line) % TRACK_ENTRIES);
}

inline bool is_tracked(uint64_t line) {
  const TrackEntry& e = tracked[track_slot(line)];
  return e.valid && e.line == line;
}

inline void set_tracked(uint64_t line, uint8_t state) {
  TrackEntry& e = tracked[track_slot(line)];
  e.line = line;
  e.state = state;
  e.valid = true;
}

inline void clear_tracked(uint64_t line) {
  TrackEntry& e = tracked[track_slot(line)];
  if (e.valid && e.line == line)
    e.valid = false;
}

inline bool add_delta(uint64_t line, int32_t delta, uint64_t& result) {
  if (delta >= 0) {
    const uint64_t amount = static_cast<uint32_t>(delta);
    if (line > UINT64_MAX - amount)
      return false;
    result = line + amount;
    return true;
  }
  const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(delta));
  if (line < amount)
    return false;
  result = line - amount;
  return true;
}

inline bool line_delta(uint64_t current, uint64_t previous, int32_t& result) {
  if (current >= previous) {
    const uint64_t d = current - previous;
    if (d > 0x7fffffffULL)
      return false;
    result = static_cast<int32_t>(d);
    return true;
  }
  const uint64_t d = previous - current;
  if (d > 0x7fffffffULL)
    return false;
  result = -static_cast<int32_t>(d);
  return true;
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(model, 0, sizeof(model));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  clear_tracked(line);

  PcEntry& e = pc_table[ip % PC_ENTRIES];
  if (!e.valid || e.tag != ip) {
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    return;
  }

  int32_t observed = 0;
  if (!line_delta(line, e.last_line, observed)) {
    e.prev1 = e.prev2 = 0;
    e.hist_count = 0;
    e.last_line = line;
    return;
  }

  if (observed != 0) {
    if (e.hist_count >= 2)
      train_model(ip, e.prev2, e.prev1, observed);

    e.prev2 = e.prev1;
    e.prev1 = observed;
    if (e.hist_count < 2)
      ++e.hist_count;
  }
  e.last_line = line;

  if (e.hist_count < 2)
    return;

  uint64_t cursor = line;
  int32_t d1 = e.prev2;
  int32_t d2 = e.prev1;
  for (int depth = 0; depth < MAX_CHAIN; ++depth) {
    ModelEntry* m = find_model(ip, d1, d2);
    if (m == nullptr || m->confidence < 2 || m->predicted == 0)
      break;

    uint64_t target = 0;
    if (!add_delta(cursor, m->predicted, target))
      break;
    // Do not infer physical adjacency across a 4 KiB page boundary.
    if ((target >> 6) != (line >> 6))
      break;

    if (!is_tracked(target)) {
      if (prefetch_line(target << 6, 1) == 0)
        break;
      set_tracked(target, 1);
    }

    cursor = target;
    d1 = d2;
    d2 = m->predicted;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0)
    clear_tracked(evicted_addr >> 6);

  const uint64_t line = addr >> 6;
  if (prefetch)
    set_tracked(line, 2);
  else
    clear_tracked(line);
}