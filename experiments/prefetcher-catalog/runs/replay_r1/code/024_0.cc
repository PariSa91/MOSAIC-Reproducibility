#include "pf_api.h"

namespace {
constexpr unsigned kPcCount = 256;
constexpr unsigned kPatternCount = 256;
constexpr unsigned kTrackSets = 64;
constexpr unsigned kTrackWays = 4;
constexpr unsigned kRecentCount = 256;
constexpr int64_t kMaxStride = 4096;
constexpr int kMaxPatternDelta = 256;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t stride;
  int16_t older_delta;
  int16_t last_delta;
  uint16_t generation;
  uint8_t stride_conf;
  uint8_t utility;
  uint8_t history_count;
  uint8_t valid;
};

struct DeltaEntry {
  uint64_t ip;
  int16_t previous;
  int16_t next;
  uint8_t confidence;
  uint8_t valid;
};

struct ContextEntry {
  uint64_t ip;
  int16_t older;
  int16_t previous;
  int16_t next;
  uint8_t confidence;
  uint8_t valid;
};

// state: 1 = pending, 2 = filled in L1 but unused, 3 = demand seen.
struct TrackEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
  uint8_t fill_l1;
};

struct RecentEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t valid;
};

PcEntry pc_table[kPcCount];
DeltaEntry delta_table[kPatternCount];
ContextEntry context_table[kPatternCount];
TrackEntry tracked[kTrackSets][kTrackWays];
RecentEntry recent[kRecentCount];
uint32_t operate_stamp;

unsigned pc_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) & (kPcCount - 1));
}

unsigned delta_index(uint64_t ip, int16_t previous) {
  const uint64_t d = static_cast<uint16_t>(previous);
  return static_cast<unsigned>((ip ^ (ip >> 17) ^
      (d * 0x9e3779b97f4a7c15ULL)) & (kPatternCount - 1));
}

unsigned context_index(uint64_t ip, int16_t older, int16_t previous) {
  uint64_t x = ip ^ (ip >> 19);
  x ^= static_cast<uint64_t>(static_cast<uint16_t>(older)) *
       0xbf58476d1ce4e5b9ULL;
  x ^= static_cast<uint64_t>(static_cast<uint16_t>(previous)) *
       0x94d049bb133111ebULL;
  return static_cast<unsigned>(x & (kPatternCount - 1));
}

unsigned tracked_set(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) &
                               (kTrackSets - 1));
}

unsigned recent_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 13) ^ (line >> 27)) &
                               (kRecentCount - 1));
}

void adjust_utility(unsigned index, uint16_t generation, int amount) {
  PcEntry& e = pc_table[index];
  if (!e.valid || e.generation != generation) return;
  int value = static_cast<int>(e.utility) + amount;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  e.utility = static_cast<uint8_t>(value);
}

void train_delta(uint64_t ip, int16_t previous, int16_t next) {
  DeltaEntry& e = delta_table[delta_index(ip, previous)];
  if (!e.valid || e.ip != ip || e.previous != previous) {
    e.ip = ip;
    e.previous = previous;
    e.next = next;
    e.confidence = 1;
    e.valid = 1;
  } else if (e.next == next) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.next = next;
    e.confidence = 1;
  }
}

void train_context(uint64_t ip, int16_t older, int16_t previous, int16_t next) {
  ContextEntry& e = context_table[context_index(ip, older, previous)];
  if (!e.valid || e.ip != ip || e.older != older || e.previous != previous) {
    e.ip = ip;
    e.older = older;
    e.previous = previous;
    e.next = next;
    e.confidence = 1;
    e.valid = 1;
  } else if (e.next == next) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.next = next;
    e.confidence = 1;
  }
}

bool predict_delta(uint64_t ip, int16_t older, int16_t previous,
                   bool have_two, int32_t stride, uint8_t stride_conf,
                   int16_t& prediction, uint8_t& strength) {
  if (have_two) {
    const ContextEntry& e = context_table[context_index(ip, older, previous)];
    if (e.valid && e.ip == ip && e.older == older &&
        e.previous == previous && e.confidence >= 2) {
      prediction = e.next;
      strength = e.confidence;
      return true;
    }
  }
  const DeltaEntry& e = delta_table[delta_index(ip, previous)];
  if (e.valid && e.ip == ip && e.previous == previous && e.confidence >= 2) {
    prediction = e.next;
    strength = e.confidence;
    return true;
  }
  if (stride_conf >= 2 && stride != 0 &&
      stride >= -kMaxPatternDelta && stride <= kMaxPatternDelta) {
    prediction = static_cast<int16_t>(stride);
    strength = stride_conf;
    return true;
  }
  return false;
}

bool make_target(uint64_t line, int64_t delta, uint64_t& target) {
  const uint64_t max_line = UINT64_MAX >> 6;
  if (delta >= 0) {
    const uint64_t d = static_cast<uint64_t>(delta);
    if (line > max_line - d) return false;
    target = line + d;
  } else {
    const uint64_t d = static_cast<uint64_t>(-(delta + 1)) + 1;
    if (line < d) return false;
    target = line - d;
  }
  return (target >> 6) == (line >> 6);
}

TrackEntry* find_tracked(uint64_t line) {
  const unsigned set = tracked_set(line);
  for (unsigned way = 0; way < kTrackWays; ++way) {
    TrackEntry& t = tracked[set][way];
    if (t.state == 0 || t.line != line) continue;
    const uint32_t age = static_cast<uint32_t>(operate_stamp - t.stamp);
    if ((t.state == 1 && age > 1024) ||
        (t.state == 2 && age > 2048) ||
        (t.state == 3 && age > 256)) {
      t.state = 0;
      continue;
    }
    return &t;
  }
  return nullptr;
}

TrackEntry* allocate_tracked(uint64_t line) {
  const unsigned set = tracked_set(line);
  unsigned victim = 0;
  uint32_t oldest = 0;
  for (unsigned way = 0; way < kTrackWays; ++way) {
    TrackEntry& t = tracked[set][way];
    if (t.state == 0) return &t;
    const uint32_t age = static_cast<uint32_t>(operate_stamp - t.stamp);
    if (way == 0 || age > oldest) {
      oldest = age;
      victim = way;
    }
  }
  return &tracked[set][victim];
}

bool recently_demanded(uint64_t line) {
  RecentEntry& r = recent[recent_index(line)];
  if (!r.valid || r.line != line) return false;
  if (static_cast<uint32_t>(operate_stamp - r.stamp) > 48) {
    r.valid = 0;
    return false;
  }
  return true;
}

void remember_demand(uint64_t line) {
  RecentEntry& r = recent[recent_index(line)];
  r.line = line;
  r.stamp = operate_stamp;
  r.valid = 1;
}

// Returns 1 if accepted, 2 if filtered as redundant, and 0 if refused.
int issue_prefetch(uint64_t line, bool fill_l1, unsigned owner,
                   uint16_t generation) {
  if (recently_demanded(line) || find_tracked(line) != nullptr) return 2;
  if (prefetch_line(line << 6, fill_l1 ? 1 : 0) == 0) return 0;

  TrackEntry* t = allocate_tracked(line);
  t->line = line;
  t->stamp = operate_stamp;
  t->owner = static_cast<uint16_t>(owner);
  t->generation = generation;
  t->state = 1;
  t->fill_l1 = fill_l1 ? 1 : 0;
  return 1;
}

void note_demand(uint64_t line, bool useful, unsigned current_owner) {
  remember_demand(line);
  TrackEntry* t = find_tracked(line);
  if (t != nullptr) {
    if (useful) adjust_utility(t->owner, t->generation, 2);
    t->state = 3;
    t->stamp = operate_stamp;
  } else if (useful) {
    PcEntry& e = pc_table[current_owner];
    if (e.valid) adjust_utility(current_owner, e.generation, 1);
  }
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  TrackEntry* t = find_tracked(evicted_addr >> 6);
  if (t == nullptr) return;
  if (t->state == 2) adjust_utility(t->owner, t->generation, -2);
  t->state = 0;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(delta_table, 0, sizeof(delta_table));
  memset(context_table, 0, sizeof(context_table));
  memset(tracked, 0, sizeof(tracked));
  memset(recent, 0, sizeof(recent));
  operate_stamp = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_stamp;

  const uint64_t line = addr >> 6;
  const unsigned index = pc_index(ip);
  note_demand(line, useful_prefetch != 0, index);

  PcEntry& e = pc_table[index];
  if (!e.valid || e.ip != ip) {
    const uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    e.ip = ip;
    e.last_line = line;
    e.stride = 0;
    e.older_delta = 0;
    e.last_delta = 0;
    e.generation = generation;
    e.stride_conf = 0;
    e.utility = 8;
    e.history_count = 0;
    e.valid = 1;
    return;
  }

  int64_t delta = 0;
  bool in_range = true;
  if (line >= e.last_line) {
    const uint64_t diff = line - e.last_line;
    if (diff > static_cast<uint64_t>(kMaxStride)) in_range = false;
    else delta = static_cast<int64_t>(diff);
  } else {
    const uint64_t diff = e.last_line - line;
    if (diff > static_cast<uint64_t>(kMaxStride)) in_range = false;
    else delta = -static_cast<int64_t>(diff);
  }

  if (in_range && delta != 0) {
    const bool pattern_valid = delta >= -kMaxPatternDelta &&
                               delta <= kMaxPatternDelta;
    if (pattern_valid && e.history_count >= 1)
      train_delta(ip, e.last_delta, static_cast<int16_t>(delta));
    if (pattern_valid && e.history_count >= 2)
      train_context(ip, e.older_delta, e.last_delta,
                    static_cast<int16_t>(delta));

    if (delta == e.stride) {
      if (e.stride_conf < 7) ++e.stride_conf;
    } else {
      e.stride = static_cast<int32_t>(delta);
      e.stride_conf = 1;
    }

    if (pattern_valid) {
      if (e.history_count == 0) {
        e.last_delta = static_cast<int16_t>(delta);
        e.history_count = 1;
      } else {
        e.older_delta = e.last_delta;
        e.last_delta = static_cast<int16_t>(delta);
        e.history_count = 2;
      }
    } else {
      e.history_count = 0;
    }

    int16_t first_prediction = 0;
    uint8_t first_strength = 0;
    const bool ready = predict_delta(ip, e.older_delta, e.last_delta,
                                     e.history_count >= 2, e.stride,
                                     e.stride_conf, first_prediction,
                                     first_strength);
    if (ready) {
      int l1_degree = 1;
      if (e.utility >= 10 && first_strength >= 3) l1_degree = 2;
      if (e.utility >= 13 && first_strength >= 5) l1_degree = 3;

      int horizon = l1_degree;
      if (e.utility >= 8 && first_strength >= 3) horizon += 2;
      if (e.utility >= 12 && first_strength >= 5) horizon += 2;
      if (horizon > 7) horizon = 7;

      uint64_t target_line = line;
      int16_t older = e.older_delta;
      int16_t previous = e.last_delta;
      bool have_two = e.history_count >= 2;
      int accepted = 0;
      for (int distance = 1; distance <= horizon && accepted < 3; ++distance) {
        int16_t predicted = 0;
        uint8_t strength = 0;
        if (!predict_delta(ip, older, previous, have_two, e.stride,
                           e.stride_conf, predicted, strength))
          break;

        uint64_t next_line = 0;
        if (!make_target(target_line, predicted, next_line)) break;
        target_line = next_line;
        older = previous;
        previous = predicted;
        have_two = true;

        const bool fill_l1 = distance <= l1_degree;
        const int result = issue_prefetch(target_line, fill_l1, index,
                                          e.generation);
        if (result == 0) break;
        if (result == 1) ++accepted;
      }
    }
  } else if (!in_range) {
    e.stride = 0;
    e.stride_conf = 0;
    e.history_count = 0;
  }

  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  process_eviction(evicted_addr);

  TrackEntry* t = find_tracked(addr >> 6);
  if (t == nullptr) return;
  if (prefetch) {
    if (t->state == 1 && t->fill_l1) t->state = 2;
  } else if (t->state == 1) {
    // A demand fill may race an accepted L1 or L2-only prefetch.
    t->state = 3;
    t->stamp = operate_stamp;
  }
}