#include "pf_api.h"

namespace {
constexpr unsigned kPcCount = 256;
constexpr unsigned kCorrelationCount = 512;
constexpr unsigned kTrackedCount = 512;
constexpr unsigned kRecentCount = 128;
constexpr int64_t kMaxStride = 4096;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t stride;
  int16_t previous_delta;
  uint8_t generation;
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

// state: 1 = accepted/in flight, 2 = filled in L1 but unused, 3 = demand-seen.
struct TrackedEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t owner;
  uint8_t generation;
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
TrackedEntry tracked_table[kTrackedCount];
RecentEntry recent_table[kRecentCount];
uint32_t operate_stamp;

unsigned pc_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) & (kPcCount - 1));
}

unsigned correlation_index(uint64_t ip, int16_t previous_delta) {
  const uint64_t d = static_cast<uint16_t>(previous_delta);
  const uint64_t hash = ip ^ (ip >> 17) ^ (d * 0x9e3779b97f4a7c15ULL);
  return static_cast<unsigned>(hash & (kCorrelationCount - 1));
}

unsigned tracked_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) &
                               (kTrackedCount - 1));
}

unsigned recent_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 13) ^ (line >> 27)) &
                               (kRecentCount - 1));
}

void adjust_utility(unsigned index, uint8_t generation, int delta) {
  PcEntry& e = pc_table[index];
  if (!e.valid || e.generation != generation) return;
  int value = static_cast<int>(e.utility) + delta;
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
  // Avoid assuming that physically adjacent pages form a useful stream.
  return (target >> 6) == (line >> 6);
}

TrackedEntry* find_tracked(uint64_t line) {
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.state == 0 || t.line != line) return nullptr;
  const uint32_t age = static_cast<uint32_t>(operate_stamp - t.stamp);
  if ((t.state == 1 && age > 1024) ||
      (t.state == 2 && age > 2048) ||
      (t.state == 3 && age > 256)) {
    t.state = 0;
    return nullptr;
  }
  return &t;
}

bool recently_demanded(uint64_t line) {
  RecentEntry& r = recent_table[recent_index(line)];
  if (!r.valid || r.line != line) return false;
  if (static_cast<uint32_t>(operate_stamp - r.stamp) > 48) {
    r.valid = 0;
    return false;
  }
  return true;
}

void remember_demand(uint64_t line) {
  RecentEntry& r = recent_table[recent_index(line)];
  r.line = line;
  r.stamp = operate_stamp;
  r.valid = 1;
}

// Returns 1 for accepted, 2 for a filtered duplicate/recent demand, 0 if refused.
int issue_prefetch(uint64_t line, bool fill_l1, unsigned owner,
                   uint8_t generation) {
  if (recently_demanded(line) || find_tracked(line) != nullptr) return 2;
  if (prefetch_line(line << 6, fill_l1 ? 1 : 0) == 0) return 0;

  TrackedEntry& t = tracked_table[tracked_index(line)];
  t.line = line;
  t.stamp = operate_stamp;
  t.owner = static_cast<uint8_t>(owner);
  t.generation = generation;
  t.state = 1;
  t.fill_l1 = fill_l1 ? 1 : 0;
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
  memset(tracked_table, 0, sizeof(tracked_table));
  memset(recent_table, 0, sizeof(recent_table));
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
    const uint8_t generation = static_cast<uint8_t>(e.generation + 1);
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

    int l1_degree = 0;
    int horizon = 0;
    const bool stride_ready = e.confidence >= 2;
    const bool correlation_ready = e.previous_valid &&
        correlated_delta(ip, e.previous_delta, *reinterpret_cast<int16_t*>(&e.previous_delta));

    // Keep at least one near prediction for a trained stream. Higher utility
    // earns more L1 coverage and a farther, lower-pollution L2 horizon.
    if (stride_ready || correlation_ready) {
      l1_degree = 1;
      if (e.utility >= 7 && e.confidence >= 3) l1_degree = 2;
      if (e.utility <= 2) l1_degree = 1;
      horizon = l1_degree;
      if (e.utility >= 8 && e.confidence >= 3) horizon = l1_degree + 2;
      if (e.utility >= 12 && e.confidence >= 4) horizon = l1_degree + 4;
    }

    int accepted = 0;
    uint64_t target_line = line;
    int16_t cursor_delta = static_cast<int16_t>(delta);
    for (int distance = 1; distance <= horizon && accepted < 4; ++distance) {
      int16_t next_correlated = 0;
      int64_t prediction_delta;
      if (correlated_delta(ip, cursor_delta, next_correlated))
        prediction_delta = next_correlated;
      else if (stride_ready)
        prediction_delta = e.stride;
      else
        break;

      uint64_t next_line;
      if (!make_target(target_line, prediction_delta, next_line)) break;
      target_line = next_line;
      cursor_delta = static_cast<int16_t>(prediction_delta);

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
    // A demand fill may have raced an accepted prefetch.
    t->state = 3;
    t->stamp = operate_stamp;
  }
}