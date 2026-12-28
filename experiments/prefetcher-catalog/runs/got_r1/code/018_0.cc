#include "pf_api.h"

namespace {
constexpr std::size_t PC_ENTRIES = 256;
constexpr std::size_t CORR_ENTRIES = 512;
constexpr std::size_t TRACK_SETS = 128;
constexpr std::size_t TRACK_WAYS = 4;
constexpr unsigned MAX_ISSUES_PER_ACCESS = 4;
constexpr uint64_t TRACK_LIFETIME = 256;
constexpr uint8_t MIN_DEGREE = 1;
constexpr uint8_t MAX_DEGREE = 4;
constexpr uint8_t INITIAL_DEGREE = 2;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t d1;
  int32_t d2;
  int32_t stride;
  uint16_t generation;
  int8_t feedback;
  uint8_t degree;
  uint8_t stride_confidence;
  bool valid;
};

struct CorrEntry {
  uint32_t key;
  int32_t next_delta;
  uint8_t confidence;
  bool valid;
};

// state: 1=request outstanding, 2=prefetch resident and unused,
// 3=demand raced the prefetch, 4=prefetch was useful.
struct TrackEntry {
  uint64_t line;
  uint64_t last_touch;
  uint16_t generation;
  uint16_t owner_slot;
  uint8_t state;
  bool valid;
};

static_assert(sizeof(PcEntry) * PC_ENTRIES +
              sizeof(CorrEntry) * CORR_ENTRIES +
              sizeof(TrackEntry) * TRACK_SETS * TRACK_WAYS +
              sizeof(uint8_t) * TRACK_SETS <= 32768,
              "prefetch metadata exceeds 32 KiB");

PcEntry pc_table[PC_ENTRIES];
CorrEntry corr_table[CORR_ENTRIES];
TrackEntry tracked[TRACK_SETS * TRACK_WAYS];
uint8_t track_hand[TRACK_SETS];
uint64_t access_count;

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

inline std::size_t track_set(uint64_t line) {
  return static_cast<std::size_t>(mix64(line)) & (TRACK_SETS - 1);
}

inline TrackEntry* find_track(uint64_t line) {
  const std::size_t base = track_set(line) * TRACK_WAYS;
  for (std::size_t i = 0; i < TRACK_WAYS; ++i) {
    TrackEntry& t = tracked[base + i];
    if (!t.valid)
      continue;
    if (access_count - t.last_touch > TRACK_LIFETIME) {
      t.valid = false;
      continue;
    }
    if (t.line == line) {
      t.last_touch = access_count;
      return &t;
    }
  }
  return nullptr;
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
  if (score >= 4) {
    if (e->degree < MAX_DEGREE)
      ++e->degree;
    score -= 4;
  } else if (score <= -3) {
    if (e->degree > MIN_DEGREE)
      --e->degree;
    score += 3;
  }
  if (score > 7) score = 7;
  if (score < -7) score = -7;
  e->feedback = static_cast<int8_t>(score);
}

inline void remember_request(uint64_t line, std::size_t owner_slot,
                             const PcEntry& owner) {
  const std::size_t set = track_set(line);
  const std::size_t base = set * TRACK_WAYS;
  std::size_t selected = base + track_hand[set];
  for (std::size_t i = 0; i < TRACK_WAYS; ++i) {
    if (!tracked[base + i].valid) {
      selected = base + i;
      break;
    }
  }
  track_hand[set] = static_cast<uint8_t>((selected - base + 1) % TRACK_WAYS);
  TrackEntry& t = tracked[selected];
  t.line = line;
  t.last_touch = access_count;
  t.owner_slot = static_cast<uint16_t>(owner_slot);
  t.generation = owner.generation;
  t.state = 1;
  t.valid = true;
}

inline bool get_delta(uint64_t line, uint64_t previous, int32_t& delta) {
  if (line >= previous) {
    const uint64_t diff = line - previous;
    if (diff > 0x7fffffffULL)
      return false;
    delta = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = previous - line;
    if (diff > 0x7fffffffULL)
      return false;
    delta = -static_cast<int32_t>(diff);
  }
  return true;
}

inline void train_context(uint32_t key, int32_t observed_delta) {
  CorrEntry& c = corr_table[corr_index(key)];
  if (!c.valid || c.key != key) {
    c.key = key;
    c.next_delta = observed_delta;
    c.confidence = 1;
    c.valid = true;
    return;
  }
  if (c.next_delta == observed_delta) {
    if (c.confidence < 3)
      ++c.confidence;
  } else if (c.confidence > 1) {
    --c.confidence;
  } else {
    c.next_delta = observed_delta;
    c.confidence = 1;
  }
}

inline bool predict_delta(uint32_t key, int32_t& delta,
                          uint8_t& confidence) {
  const CorrEntry& c = corr_table[corr_index(key)];
  if (!c.valid || c.key != key || c.confidence < 2 || c.next_delta == 0)
    return false;
  delta = c.next_delta;
  confidence = c.confidence;
  return true;
}

inline bool add_delta(uint64_t line, int32_t delta, uint64_t& target) {
  const uint64_t max_line = (~uint64_t(0)) >> 6;
  if (delta > 0) {
    const uint64_t step = static_cast<uint32_t>(delta);
    if (step > max_line - line)
      return false;
    target = line + step;
  } else {
    const uint64_t step = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (step > line)
      return false;
    target = line - step;
  }
  return target <= max_line;
}

inline bool in_page(uint64_t target, uint64_t current) {
  return (target >> 6) == (current >> 6);
}

inline bool issue_one(uint64_t target, uint64_t current, unsigned depth,
                      std::size_t slot, const PcEntry& owner,
                      unsigned& issued) {
  if (!in_page(target, current) || target == current || find_track(target))
    return true;
  if (issued >= MAX_ISSUES_PER_ACCESS)
    return false;
  // The closest prediction is brought to L1D; farther lookahead warms L2.
  const int fill_l1 = depth == 1 ? 1 : 0;
  if (prefetch_line(target << 6, fill_l1) == 0)
    return false;
  remember_request(target, slot, owner);
  ++issued;
  return true;
}

inline void issue_stride(uint64_t line, int32_t stride, unsigned degree,
                         std::size_t slot, const PcEntry& owner,
                         unsigned& issued) {
  uint64_t predicted = line;
  for (unsigned depth = 1; depth <= degree; ++depth) {
    if (!add_delta(predicted, stride, predicted) || !in_page(predicted, line))
      break;
    if (!issue_one(predicted, line, depth, slot, owner, issued))
      break;
  }
}

inline void issue_correlation(uint64_t line, uint64_t ip,
                              int32_t older, int32_t newer, unsigned degree,
                              std::size_t slot, const PcEntry& owner,
                              unsigned& issued) {
  uint64_t predicted = line;
  for (unsigned depth = 1; depth <= degree; ++depth) {
    int32_t next_delta;
    uint8_t confidence;
    if (!predict_delta(context_key(ip, older, newer), next_delta, confidence))
      break;
    if (depth > 1 && confidence < 3)
      break;
    uint64_t target;
    if (!add_delta(predicted, next_delta, target) || !in_page(target, line))
      break;
    if (!issue_one(target, line, depth, slot, owner, issued))
      break;
    predicted = target;
    older = newer;
    newer = next_delta;
  }
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(corr_table, 0, sizeof(corr_table));
  memset(tracked, 0, sizeof(tracked));
  memset(track_hand, 0, sizeof(track_hand));
  access_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++access_count;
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
    e.stride = 0;
    e.generation = generation;
    e.feedback = 0;
    e.degree = INITIAL_DEGREE;
    e.stride_confidence = 0;
    e.valid = true;
    return;
  }

  int32_t delta;
  if (!get_delta(line, e.last_line, delta)) {
    e.last_line = line;
    e.d1 = 0;
    e.d2 = 0;
    e.stride = 0;
    e.stride_confidence = 0;
    return;
  }

  if (delta != 0) {
    if (e.d1 != 0 && e.d2 != 0)
      train_context(context_key(ip, e.d2, e.d1), delta);

    if (delta == e.stride) {
      if (e.stride_confidence < 3)
        ++e.stride_confidence;
    } else {
      e.stride = delta;
      e.stride_confidence = 1;
    }

    e.d2 = e.d1;
    e.d1 = delta;

    int32_t correlated_delta;
    uint8_t correlated_confidence = 0;
    const bool have_correlation = e.d2 != 0 &&
        predict_delta(context_key(ip, e.d2, e.d1), correlated_delta,
                      correlated_confidence);
    const bool use_correlation = have_correlation &&
        (e.stride_confidence < 3 || correlated_confidence >= 3);

    unsigned issued = 0;
    if (use_correlation) {
      issue_correlation(line, ip, e.d2, e.d1, e.degree, slot, e, issued);
    } else if (e.stride_confidence >= 2) {
      issue_stride(line, e.stride, e.degree, slot, e, issued);
    }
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