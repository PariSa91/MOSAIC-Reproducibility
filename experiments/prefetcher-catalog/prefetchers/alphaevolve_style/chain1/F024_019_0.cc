#include "pf_api.h"

namespace {
constexpr unsigned kPcCount = 256;
constexpr unsigned kCorrelationCount = 256;
constexpr unsigned kTrackedSets = 128;
constexpr unsigned kTrackedWays = 4;
constexpr unsigned kRecentCount = 256;
constexpr int64_t kMaxStride = 2048;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  int16_t previous_delta;
  uint8_t confidence;
  uint8_t utility;
  uint8_t valid;
  uint8_t previous_valid;
};

struct CorrelationEntry {
  uint64_t ip;
  int16_t previous_delta;
  int16_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

// state: 1 = request pending, 2 = arrived in L1 unused, 3 = demand seen.
struct TrackedEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t generation;
  uint8_t owner;
  uint8_t state;
  uint8_t fill_l1;
};

struct RecentEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t valid;
};

PcEntry pc_table[kPcCount];
CorrelationEntry correlation_table[kCorrelationCount];
TrackedEntry tracked[kTrackedSets][kTrackedWays];
RecentEntry recent[kRecentCount];
uint32_t operate_stamp;

unsigned pc_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) & (kPcCount - 1));
}

unsigned correlation_index(uint64_t ip, int16_t delta) {
  const uint64_t d = static_cast<uint16_t>(delta);
  return static_cast<unsigned>((ip ^ (ip >> 17) ^
      (d * 0x9e3779b97f4a7c15ULL)) & (kCorrelationCount - 1));
}

unsigned tracked_set(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) &
                               (kTrackedSets - 1));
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

void train_correlation(uint64_t ip, int16_t previous, int16_t next) {
  CorrelationEntry& c = correlation_table[correlation_index(ip, previous)];
  if (!c.valid || c.ip != ip || c.previous_delta != previous) {
    c.ip = ip;
    c.previous_delta = previous;
    c.next_delta = next;
    c.confidence = 1;
    c.valid = 1;
  } else if (c.next_delta == next) {
    if (c.confidence < 7) ++c.confidence;
  } else {
    c.next_delta = next;
    c.confidence = 1;
  }
}

bool correlated_delta(uint64_t ip, int16_t previous, int16_t& next) {
  const CorrelationEntry& c = correlation_table[correlation_index(ip, previous)];
  if (!c.valid || c.ip != ip || c.previous_delta != previous || c.confidence < 2)
    return false;
  next = c.next_delta;
  return true;
}

bool make_target(uint64_t line, int64_t delta, uint64_t& target) {
  const __int128 candidate = static_cast<__int128>(line) + delta;
  if (candidate < 0 || candidate > static_cast<__int128>(UINT64_MAX >> 6))
    return false;
  target = static_cast<uint64_t>(candidate);
  // Restrict predictions to the current 4 KiB physical page.
  return (target >> 6) == (line >> 6);
}

TrackedEntry* find_tracked(uint64_t line) {
  const unsigned set = tracked_set(line);
  for (unsigned way = 0; way < kTrackedWays; ++way) {
    TrackedEntry& t = tracked[set][way];
    if (t.state == 0 || t.line != line) continue;
    const uint32_t age = static_cast<uint32_t>(operate_stamp - t.stamp);
    if ((t.state == 1 && age > 512) ||
        (t.state == 2 && age > 2048) ||
        (t.state == 3 && age > 256)) {
      t.state = 0;
      continue;
    }
    return &t;
  }
  return nullptr;
}

TrackedEntry* allocate_tracked(uint64_t line) {
  const unsigned set = tracked_set(line);
  unsigned victim = 0;
  uint32_t oldest = 0;
  for (unsigned way = 0; way < kTrackedWays; ++way) {
    TrackedEntry& t = tracked[set][way];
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

// Return 1 when accepted, 2 when filtered as redundant, and 0 when refused.
int issue_prefetch(uint64_t line, bool fill_l1, unsigned owner,
                   uint16_t generation) {
  if (recently_demanded(line) || find_tracked(line) != nullptr) return 2;
  if (prefetch_line(line << 6, fill_l1 ? 1 : 0) == 0) return 0;

  TrackedEntry* t = allocate_tracked(line);
  t->line = line;
  t->stamp = operate_stamp;
  t->generation = generation;
  t->owner = static_cast<uint8_t>(owner);
  t->state = 1;
  t->fill_l1 = fill_l1 ? 1 : 0;
  return 1;
}

void note_demand(uint64_t line, bool useful, unsigned current_owner) {
  remember_demand(line);
  TrackedEntry* t = find_tracked(line);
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
  TrackedEntry* t = find_tracked(evicted_addr >> 6);
  if (t == nullptr) return;
  if (t->state == 2) adjust_utility(t->owner, t->generation, -2);
  t->state = 0;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(correlation_table, 0, sizeof(correlation_table));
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
    e.previous_delta = 0;
    e.generation = generation;
    e.confidence = 0;
    e.utility = 8;
    e.valid = 1;
    e.previous_valid = 0;
    return;
  }

  const __int128 wide_delta = static_cast<__int128>(line) -
                              static_cast<__int128>(e.last_line);
  if (wide_delta != 0 && wide_delta >= -kMaxStride &&
      wide_delta <= kMaxStride) {
    const int64_t delta = static_cast<int64_t>(wide_delta);

    if (e.previous_valid && delta >= -256 && delta <= 256)
      train_correlation(ip, e.previous_delta, static_cast<int16_t>(delta));
    e.previous_valid = (delta >= -256 && delta <= 256);
    if (e.previous_valid) e.previous_delta = static_cast<int16_t>(delta);

    if (delta == e.stride) {
      if (e.confidence < 7) ++e.confidence;
    } else {
      e.stride = static_cast<int32_t>(delta);
      e.confidence = 1;
    }

    const bool stride_ready = e.confidence >= 2;
    int16_t first_correlated = 0;
    const bool correlation_ready = e.previous_valid &&
        correlated_delta(ip, e.previous_delta, first_correlated);

    int l1_degree = 0;
    int horizon = 0;
    if (stride_ready || correlation_ready) {
      l1_degree = 1;
      if (e.utility >= 9 && e.confidence >= 4) l1_degree = 2;
      if (e.utility >= 13 && e.confidence >= 6) l1_degree = 3;
      horizon = l1_degree;
      if (e.utility >= 10 && e.confidence >= 4) horizon += 2;
      if (e.utility >= 13 && e.confidence >= 5) horizon += 2;
      if (horizon > 7) horizon = 7;
    }

    uint64_t target_line = line;
    int16_t cursor_delta = e.previous_valid ? e.previous_delta : 0;
    int accepted = 0;
    for (int distance = 1; distance <= horizon && accepted < 4; ++distance) {
      int16_t next_correlated = 0;
      int64_t prediction_delta;
      if (e.previous_valid && correlated_delta(ip, cursor_delta, next_correlated))
        prediction_delta = next_correlated;
      else if (stride_ready)
        prediction_delta = e.stride;
      else
        break;

      uint64_t next_line;
      if (!make_target(target_line, prediction_delta, next_line)) break;
      target_line = next_line;
      cursor_delta = static_cast<int16_t>(prediction_delta);

      // The near horizon is latency-sensitive; farther requests stay in L2.
      const bool fill_l1 = distance <= l1_degree;
      const int result = issue_prefetch(target_line, fill_l1, index, e.generation);
      if (result == 0) break;
      if (result == 1) ++accepted;
    }
  } else if (wide_delta != 0) {
    e.stride = 0;
    e.confidence = 0;
    e.previous_valid = 0;
  }

  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  process_eviction(evicted_addr);

  TrackedEntry* t = find_tracked(addr >> 6);
  if (t == nullptr) return;
  if (prefetch) {
    if (t->state == 1 && t->fill_l1) t->state = 2;
  } else if (t->state == 1) {
    // A demand fill may race an accepted L1 or L2 prefetch.
    t->state = 3;
    t->stamp = operate_stamp;
  }
}