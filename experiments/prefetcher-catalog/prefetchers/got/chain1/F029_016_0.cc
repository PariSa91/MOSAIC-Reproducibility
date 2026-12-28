#include "pf_api.h"

namespace {
constexpr std::size_t PC_ENTRIES = 256;
constexpr std::size_t CORR_ENTRIES = 1024;
constexpr std::size_t TRACK_ENTRIES = 512;
constexpr uint8_t MIN_DEGREE = 1;
constexpr uint8_t MAX_DEGREE = 4;
constexpr uint8_t INITIAL_DEGREE = 2;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t d1;
  int32_t d2;
  uint16_t generation;
  int8_t feedback;
  uint8_t degree;
  bool valid;
};

struct CorrEntry {
  uint32_t key;
  int32_t next_delta;
  uint8_t confidence;
  bool valid;
};

// State: 1=request outstanding, 2=prefetch resident and unused,
// 3=demand arrived before prefetch fill, 4=prefetch was useful.
struct TrackEntry {
  uint64_t line;
  uint16_t generation;
  uint16_t owner_slot;
  uint8_t state;
  bool valid;
};

static_assert(sizeof(PcEntry) * PC_ENTRIES +
              sizeof(CorrEntry) * CORR_ENTRIES +
              sizeof(TrackEntry) * TRACK_ENTRIES <= 32768,
              "prefetch metadata exceeds 32 KiB");

PcEntry pc_table[PC_ENTRIES];
CorrEntry corr_table[CORR_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

inline uint32_t context_key(uint64_t ip, int32_t older, int32_t newer) {
  uint64_t x = mix64(ip ^ 0x9e3779b97f4a7c15ULL);
  x ^= mix64(static_cast<uint32_t>(older) + 0x632be59bd9b4e019ULL);
  x ^= mix64(static_cast<uint32_t>(newer) + 0x8cb92baa3f3d8dd7ULL);
  x = mix64(x);
  return static_cast<uint32_t>(x ^ (x >> 32));
}

inline std::size_t corr_index(uint32_t key) {
  return static_cast<std::size_t>(mix64(key)) & (CORR_ENTRIES - 1);
}

inline std::size_t track_index(uint64_t line) {
  return static_cast<std::size_t>(mix64(line)) & (TRACK_ENTRIES - 1);
}

inline TrackEntry* find_track(uint64_t line) {
  TrackEntry& t = tracked[track_index(line)];
  return t.valid && t.line == line ? &t : nullptr;
}

inline PcEntry* owner_entry(const TrackEntry& t) {
  if (t.owner_slot >= PC_ENTRIES)
    return nullptr;
  PcEntry& e = pc_table[t.owner_slot];
  return e.valid && e.generation == t.generation ? &e : nullptr;
}

inline void apply_feedback(PcEntry* e, int amount) {
  if (!e)
    return;
  int score = static_cast<int>(e->feedback) + amount;
  if (score >= 3) {
    if (e->degree < MAX_DEGREE)
      ++e->degree;
    score -= 3;
  } else if (score <= -3) {
    if (e->degree > MIN_DEGREE)
      --e->degree;
    score += 3;
  }
  if (score > 7) score = 7;
  if (score < -7) score = -7;
  e->feedback = static_cast<int8_t>(score);
}

inline void remember_request(uint64_t line, std::size_t slot,
                             const PcEntry& owner) {
  TrackEntry& t = tracked[track_index(line)];
  t.line = line;
  t.owner_slot = static_cast<uint16_t>(slot);
  t.generation = owner.generation;
  t.state = 1;
  t.valid = true;
}

inline bool get_delta(uint64_t line, uint64_t previous, int32_t& delta) {
  if (line >= previous) {
    const uint64_t diff = line - previous;
    if (diff > static_cast<uint64_t>(INT32_MAX))
      return false;
    delta = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = previous - line;
    if (diff > static_cast<uint64_t>(INT32_MAX))
      return false;
    delta = -static_cast<int32_t>(diff);
  }
  return true;
}

inline void train_context(uint32_t key, int32_t observed_delta) {
  CorrEntry& c = corr_table[corr_index(key)];
  if (!c.valid || c.key != key || c.next_delta != observed_delta) {
    c.key = key;
    c.next_delta = observed_delta;
    c.confidence = 1;
    c.valid = true;
  } else if (c.confidence < 3) {
    ++c.confidence;
  }
}

inline bool predict_delta(uint32_t key, int32_t& delta) {
  const CorrEntry& c = corr_table[corr_index(key)];
  if (!c.valid || c.key != key || c.confidence < 2 || c.next_delta == 0)
    return false;
  delta = c.next_delta;
  return true;
}

inline bool add_delta(uint64_t line, int32_t delta, uint64_t& target) {
  if (delta > 0) {
    const uint64_t step = static_cast<uint32_t>(delta);
    if (step > (UINT64_MAX >> 6) - line)
      return false;
    target = line + step;
  } else {
    const uint64_t step = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (step > line)
      return false;
    target = line - step;
  }
  return target <= (UINT64_MAX >> 6);
}

inline void issue_correlated_prefetches(PcEntry& e, uint64_t line,
                                        uint64_t ip, std::size_t slot) {
  uint64_t predicted_line = line;
  int32_t older = e.d2;
  int32_t newer = e.d1;

  for (unsigned depth = 0; depth < e.degree; ++depth) {
    int32_t next_delta;
    if (!predict_delta(context_key(ip, older, newer), next_delta))
      break;

    uint64_t target;
    if (!add_delta(predicted_line, next_delta, target) ||
        (target >> 6) != (line >> 6))
      break;

    if (!find_track(target)) {
      if (prefetch_line(target << 6, 1) == 0)
        break;
      remember_request(target, slot, e);
    }

    predicted_line = target;
    older = newer;
    newer = next_delta;
  }
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(corr_table, 0, sizeof(corr_table));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;

  TrackEntry* demand = find_track(line);
  if (demand) {
    if (useful_prefetch) {
      apply_feedback(owner_entry(*demand), 1);
      demand->state = 4;
    } else if (demand->state == 1 && !cache_hit) {
      demand->state = 3;
    } else if (cache_hit && demand->state != 4) {
      demand->valid = false;
    }
  }

  const std::size_t slot = static_cast<std::size_t>(ip % PC_ENTRIES);
  PcEntry& e = pc_table[slot];
  if (!e.valid || e.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    if (generation == 0)
      generation = 1;
    e.tag = ip;
    e.last_line = line;
    e.d1 = 0;
    e.d2 = 0;
    e.generation = generation;
    e.feedback = 0;
    e.degree = INITIAL_DEGREE;
    e.valid = true;
    return;
  }

  int32_t delta;
  if (!get_delta(line, e.last_line, delta)) {
    e.last_line = line;
    e.d1 = 0;
    e.d2 = 0;
    return;
  }

  if (delta != 0) {
    // The prior two deltas predict the delta just observed.
    if (e.d1 != 0 && e.d2 != 0)
      train_context(context_key(ip, e.d2, e.d1), delta);

    // The updated two-delta context predicts subsequent accesses.
    e.d2 = e.d1;
    e.d1 = delta;
    if (e.d2 != 0)
      issue_correlated_prefetches(e, line, ip, slot);
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    TrackEntry* old = find_track(evicted_addr >> 6);
    if (old) {
      if (old->state == 2)
        apply_feedback(owner_entry(*old), -1);
      old->valid = false;
    }
  }

  TrackEntry* t = find_track(addr >> 6);
  if (!t)
    return;
  if (prefetch) {
    if (t->state == 3) {
      t->valid = false;
    } else {
      t->state = 2;
    }
  } else {
    t->valid = false;
  }
}