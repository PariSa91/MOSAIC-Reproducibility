#include "pf_api.h"

namespace {
constexpr std::size_t PC_ENTRIES = 1024;
constexpr std::size_t TRACK_SETS = 256;
constexpr std::size_t TRACK_WAYS = 4;
constexpr uint8_t MIN_DEGREE = 1;
constexpr uint8_t MAX_DEGREE = 6;
constexpr uint8_t INITIAL_DEGREE = 3;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  int8_t feedback;
  uint8_t degree;
  bool valid;
};

// 1 = request outstanding, 2 = prefetched line resident and unused,
// 3 = demand arrived before the prefetch fill, 4 = useful to a demand.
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

inline std::size_t track_set(uint64_t line) {
  return static_cast<std::size_t>(mix64(line) % TRACK_SETS);
}

inline TrackEntry* find_track(uint64_t line) {
  TrackEntry* set = tracked[track_set(line)];
  for (std::size_t w = 0; w < TRACK_WAYS; ++w)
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

inline void remember_request(uint64_t line, uint64_t ip, std::size_t slot) {
  const std::size_t s = track_set(line);
  TrackEntry* set = tracked[s];
  for (std::size_t w = 0; w < TRACK_WAYS; ++w) {
    if (set[w].valid && set[w].line == line)
      return;
  }

  std::size_t victim = TRACK_WAYS;
  for (std::size_t w = 0; w < TRACK_WAYS; ++w) {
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

inline void issue_stride_prefetches(PcEntry& e, uint64_t line,
                                    uint64_t ip, std::size_t slot) {
  for (unsigned d = 1; d <= e.degree; ++d) {
    const int64_t target_signed = static_cast<int64_t>(line) + e.stride * static_cast<int64_t>(d);
    if (target_signed < 0)
      break;
    const uint64_t target = static_cast<uint64_t>(target_signed);
    // Stay within the current 4 KiB page, as in the reference prefetcher.
    if ((target >> 6) != (line >> 6))
      break;
    if (find_track(target))
      continue;
    if (prefetch_line(target << 6, 1) == 0)
      break;
    remember_request(target, ip, slot);
  }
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
    if (useful_prefetch) {
      apply_feedback(owner_entry(*demand), 1);
      demand->state = 4;
    } else if (demand->state == 1) {
      demand->state = 3;
    }
  }

  const std::size_t slot = static_cast<std::size_t>(ip % PC_ENTRIES);
  PcEntry& e = pc_table[slot];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.feedback = 0;
    e.degree = INITIAL_DEGREE;
    e.valid = true;
    return;
  }

  const int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (stride != 0) {
    if (stride == e.stride)
      issue_stride_prefetches(e, line, ip, slot);
    e.stride = stride;
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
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
      // The demand arrived before the prefetched line was installed.
      t->valid = false;
    } else {
      t->state = 2;
    }
  } else {
    t->valid = false;
  }
}