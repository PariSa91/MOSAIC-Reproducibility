#include "pf_api.h"

namespace {
constexpr size_t PC_ENTRIES = 256;
constexpr size_t TRACK_SETS = 128;
constexpr size_t TRACK_WAYS = 4;
constexpr uint8_t MIN_BUDGET = 2;
constexpr uint8_t MAX_BUDGET = 8;

struct PcEntry {
  uint64_t tag;
  uint64_t page;
  uint64_t seen;
  // Two-bit saturating confidence for each of the 64 lines in a page.
  uint64_t confidence[2];
  int8_t feedback;
  uint8_t budget;
  bool valid;
};

// state: 1 = prefetch outstanding, 2 = prefetched line resident,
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

inline uint8_t get_confidence(const PcEntry& e, unsigned offset) {
  const unsigned word = offset >> 5;
  const unsigned shift = (offset & 31U) * 2U;
  return static_cast<uint8_t>((e.confidence[word] >> shift) & 3U);
}

inline void set_confidence(PcEntry& e, unsigned offset, uint8_t value) {
  const unsigned word = offset >> 5;
  const unsigned shift = (offset & 31U) * 2U;
  const uint64_t mask = uint64_t{3} << shift;
  e.confidence[word] = (e.confidence[word] & ~mask) |
                       (static_cast<uint64_t>(value & 3U) << shift);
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

inline void apply_feedback(PcEntry* e, int amount) {
  if (!e)
    return;
  int score = static_cast<int>(e->feedback) + amount;
  if (score >= 3) {
    if (e->budget < MAX_BUDGET)
      ++e->budget;
    score -= 3;
  } else if (score <= -3) {
    if (e->budget > MIN_BUDGET)
      --e->budget;
    score += 3;
  }
  if (score > 7) score = 7;
  if (score < -7) score = -7;
  e->feedback = static_cast<int8_t>(score);
}

inline void train_page(PcEntry& e) {
  for (unsigned offset = 0; offset < 64; ++offset) {
    uint8_t c = get_confidence(e, offset);
    if ((e.seen >> offset) & 1ULL) {
      if (c < 3) ++c;
    } else if (c > 0) {
      --c;
    }
    set_confidence(e, offset, c);
  }
}

inline void remember_request(uint64_t line, uint64_t ip, size_t slot) {
  const size_t s = track_set(line);
  TrackEntry* set = tracked[s];
  for (size_t w = 0; w < TRACK_WAYS; ++w) {
    if (set[w].valid && set[w].line == line)
      return;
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

inline void prefetch_footprint(PcEntry& e, uint64_t page, unsigned current_offset,
                               uint64_t ip, size_t slot) {
  uint64_t selected = 0;
  for (unsigned n = 0; n < e.budget; ++n) {
    int best_confidence = 1; // Require confidence >= 2.
    unsigned best_offset = 64;

    // Confidence breaks ties; forward page-offset distance gives a useful
    // ordering for common sequential traversals.
    for (unsigned distance = 1; distance < 64; ++distance) {
      const unsigned offset = (current_offset + distance) & 63U;
      const uint64_t bit = uint64_t{1} << offset;
      if ((selected & bit) || (e.seen & bit))
        continue;
      const int c = get_confidence(e, offset);
      if (c > best_confidence) {
        best_confidence = c;
        best_offset = offset;
      }
    }

    if (best_offset == 64)
      break;
    const uint64_t line = (page << 6) | best_offset;
    if (find_track(line)) {
      selected |= uint64_t{1} << best_offset;
      continue;
    }
    if (prefetch_line(line << 6, 1) == 0)
      break;
    remember_request(line, ip, slot);
    selected |= uint64_t{1} << best_offset;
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
    PcEntry* owner = owner_entry(*demand);
    if (useful_prefetch)
      apply_feedback(owner, 1);
    if (demand->state == 1)
      demand->state = 3;
    else if (demand->state != 3)
      demand->valid = false;
  }

  const size_t slot = static_cast<size_t>(ip % PC_ENTRIES);
  PcEntry& e = pc_table[slot];
  const uint64_t page = addr >> 12;
  const unsigned offset = static_cast<unsigned>((addr >> 6) & 63U);
  const uint64_t offset_bit = uint64_t{1} << offset;

  if (!e.valid || e.tag != ip) {
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.tag = ip;
    e.page = page;
    e.seen = offset_bit;
    e.budget = 4;
    return;
  }

  if (e.page == page) {
    e.seen |= offset_bit;
    return;
  }

  // A page transition completes one sample of this PC's spatial footprint.
  train_page(e);
  e.page = page;
  e.seen = offset_bit;
  prefetch_footprint(e, page, offset, ip, slot);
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