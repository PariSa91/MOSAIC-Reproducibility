#include "pf_api.h"

namespace {
constexpr std::size_t PC_ENTRIES = 480;
constexpr std::size_t TRACK_SETS = 512;
constexpr std::size_t TRACK_WAYS = 2;
constexpr uint8_t MIN_DEGREE = 1;
constexpr uint8_t MAX_DEGREE = 6;
constexpr uint8_t INITIAL_DEGREE = 3;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint16_t generation;
  int8_t feedback;
  uint8_t degree;
  uint8_t confidence;
  bool valid;
};

// state: 1=request outstanding, 2=prefetch resident and unused,
//        3=demand arrived before prefetch fill, 4=prefetch was useful.
struct TrackEntry {
  uint64_t line;
  uint16_t generation;
  uint16_t owner_slot;
  uint8_t state;
  bool valid;
};

static_assert(sizeof(PcEntry) * PC_ENTRIES +
              sizeof(TrackEntry) * TRACK_SETS * TRACK_WAYS +
              TRACK_SETS <= 32768,
              "prefetch metadata exceeds 32 KiB");

PcEntry pc_table[PC_ENTRIES];
TrackEntry tracked[TRACK_SETS][TRACK_WAYS];
// For each set, identifies the least-recently-used way to replace.
uint8_t lru_way[TRACK_SETS];

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

inline std::size_t track_set(uint64_t line) {
  return static_cast<std::size_t>(mix64(line)) & (TRACK_SETS - 1);
}

inline TrackEntry* find_track(uint64_t line) {
  const std::size_t set = track_set(line);
  for (std::size_t way = 0; way < TRACK_WAYS; ++way) {
    TrackEntry& t = tracked[set][way];
    if (t.valid && t.line == line) {
      lru_way[set] = static_cast<uint8_t>(1 - way);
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
  if (score >= 2) {
    if (e->degree < MAX_DEGREE)
      ++e->degree;
    score -= 2;
  } else if (score <= -2) {
    if (e->degree > MIN_DEGREE)
      --e->degree;
    score += 2;
  }
  if (score > 7) score = 7;
  if (score < -7) score = -7;
  e->feedback = static_cast<int8_t>(score);
}

inline void remember_request(uint64_t line, std::size_t slot,
                             const PcEntry& owner) {
  const std::size_t set = track_set(line);
  std::size_t victim = TRACK_WAYS;
  for (std::size_t way = 0; way < TRACK_WAYS; ++way) {
    if (!tracked[set][way].valid) {
      victim = way;
      break;
    }
  }
  if (victim == TRACK_WAYS)
    victim = lru_way[set];

  TrackEntry& t = tracked[set][victim];
  t.line = line;
  t.owner_slot = static_cast<uint16_t>(slot);
  t.generation = owner.generation;
  t.state = 1;
  t.valid = true;
  lru_way[set] = static_cast<uint8_t>(1 - victim);
}

inline bool make_target(uint64_t line, int64_t stride, unsigned distance,
                        uint64_t& target) {
  if (stride > 0) {
    const uint64_t step = static_cast<uint64_t>(stride);
    if (step > (UINT64_MAX - line) / distance)
      return false;
    target = line + step * distance;
  } else {
    const uint64_t step = static_cast<uint64_t>(-stride);
    if (step > line / distance)
      return false;
    target = line - step * distance;
  }
  return target <= (UINT64_MAX >> 6);
}

inline void issue_stride_prefetches(PcEntry& e, uint64_t line,
                                    std::size_t slot) {
  for (unsigned d = 1; d <= e.degree; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target))
      break;
    // Avoid crossing the current 4 KiB physical page boundary.
    if ((target >> 6) != (line >> 6))
      break;
    if (find_track(target))
      continue;
    if (prefetch_line(target << 6, 1) == 0)
      break;
    remember_request(target, slot, e);
  }
}

inline bool get_stride(uint64_t line, uint64_t previous, int64_t& stride) {
  if (line >= previous) {
    const uint64_t diff = line - previous;
    if (diff > static_cast<uint64_t>(INT64_MAX))
      return false;
    stride = static_cast<int64_t>(diff);
  } else {
    const uint64_t diff = previous - line;
    if (diff > static_cast<uint64_t>(INT64_MAX))
      return false;
    stride = -static_cast<int64_t>(diff);
  }
  return true;
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(tracked, 0, sizeof(tracked));
  memset(lru_way, 0, sizeof(lru_way));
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
    e.stride = 0;
    e.generation = generation;
    e.feedback = 0;
    e.degree = INITIAL_DEGREE;
    e.confidence = 0;
    e.valid = true;
    return;
  }

  int64_t stride;
  if (!get_stride(line, e.last_line, stride)) {
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    return;
  }

  if (stride != 0) {
    if (stride == e.stride) {
      if (e.confidence < 7)
        ++e.confidence;
      if (e.confidence >= 1)
        issue_stride_prefetches(e, line, slot);
    } else {
      e.confidence = 0;
    }
    e.stride = stride;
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
      // A demand already arrived before this prefetch was installed.
      t->valid = false;
    } else {
      t->state = 2;
    }
  } else {
    t->valid = false;
  }
}