#include "pf_api.h"

namespace {
constexpr unsigned kPcCount = 1024;
constexpr unsigned kCorrelationCount = 2048;
constexpr unsigned kTrackedCount = 2048;
constexpr unsigned kRecentCount = 1024;
constexpr int64_t kMaxLearnedDelta = 4096;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int64_t stride;
  int16_t previous_delta;
  uint16_t generation;
  uint8_t confidence;
  uint8_t utility;
  uint8_t valid;
};

struct CorrelationEntry {
  uint64_t ip;
  int16_t previous_delta;
  int16_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

// state: 1 = accepted request, 2 = prefetched into L1, 3 = demand seen.
struct TrackedEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner_index;
  uint16_t owner_generation;
  uint8_t state;
  uint8_t fill_l1;
};

struct RecentDemand {
  uint64_t line;
  uint32_t stamp;
  uint8_t valid;
};

PcEntry pc_table[kPcCount];
CorrelationEntry correlation_table[kCorrelationCount];
TrackedEntry tracked_table[kTrackedCount];
RecentDemand recent_demands[kRecentCount];
uint32_t operate_stamp;

unsigned pc_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) % kPcCount);
}

unsigned correlation_index(uint64_t ip, int16_t delta) {
  const uint64_t d = static_cast<uint16_t>(delta);
  return static_cast<unsigned>((ip ^ (ip >> 17) ^
      (d * 0x9e3779b97f4a7c15ULL)) % kCorrelationCount);
}

unsigned tracked_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) % kTrackedCount);
}

unsigned recent_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 13) ^ (line >> 27)) % kRecentCount);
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

bool correlated_delta(uint64_t ip, int16_t previous, int16_t& next,
                      uint8_t minimum_confidence) {
  const CorrelationEntry& c = correlation_table[correlation_index(ip, previous)];
  if (!c.valid || c.ip != ip || c.previous_delta != previous ||
      c.confidence < minimum_confidence)
    return false;
  next = c.next_delta;
  return true;
}

bool make_target(uint64_t line, int64_t delta, uint64_t& target) {
  const __int128 candidate = static_cast<__int128>(line) + delta;
  const __int128 maximum = static_cast<__int128>(UINT64_MAX >> 6);
  if (candidate < 0 || candidate > maximum) return false;
  target = static_cast<uint64_t>(candidate);
  return true;
}

bool recently_demanded(uint64_t line) {
  RecentDemand& r = recent_demands[recent_index(line)];
  if (!r.valid || r.line != line) return false;
  if (static_cast<uint32_t>(operate_stamp - r.stamp) > 48) {
    r.valid = 0;
    return false;
  }
  return true;
}

void remember_demand(uint64_t line) {
  RecentDemand& r = recent_demands[recent_index(line)];
  r.line = line;
  r.stamp = operate_stamp;
  r.valid = 1;
}

bool is_tracked(uint64_t line) {
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.state == 0 || t.line != line) return false;
  const uint32_t age = static_cast<uint32_t>(operate_stamp - t.stamp);
  if ((t.state == 1 && age > 512) || (t.state == 3 && age > 192)) {
    t.state = 0;
    return false;
  }
  return true;
}

bool issue_prefetch(uint64_t line, bool fill_l1, unsigned owner_index,
                    uint16_t owner_generation) {
  if (recently_demanded(line) || is_tracked(line)) return true;
  if (prefetch_line(line << 6, fill_l1 ? 1 : 0) == 0) return false;

  TrackedEntry& t = tracked_table[tracked_index(line)];
  t.line = line;
  t.stamp = operate_stamp;
  t.owner_index = static_cast<uint16_t>(owner_index);
  t.owner_generation = owner_generation;
  t.state = 1;
  t.fill_l1 = fill_l1 ? 1 : 0;
  return true;
}

void note_demand(uint64_t line, bool useful, unsigned current_index) {
  remember_demand(line);
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.line == line && t.state != 0) {
    if (useful) adjust_utility(t.owner_index, t.owner_generation, 2);
    t.state = 3;
    t.stamp = operate_stamp;
  } else if (useful) {
    PcEntry& e = pc_table[current_index];
    if (e.valid) adjust_utility(current_index, e.generation, 1);
  }
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  const uint64_t line = evicted_addr >> 6;
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.line != line || t.state == 0) return;
  if (t.state == 2) adjust_utility(t.owner_index, t.owner_generation, -2);
  t.state = 0;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(correlation_table, 0, sizeof(correlation_table));
  memset(tracked_table, 0, sizeof(tracked_table));
  memset(recent_demands, 0, sizeof(recent_demands));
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
    return;
  }

  const __int128 wide_delta = static_cast<__int128>(line) -
                              static_cast<__int128>(e.last_line);
  if (wide_delta != 0 && wide_delta >= -kMaxLearnedDelta &&
      wide_delta <= kMaxLearnedDelta) {
    const int64_t delta64 = static_cast<int64_t>(wide_delta);
    const int16_t delta = static_cast<int16_t>(delta64);

    if (e.previous_delta != 0)
      train_correlation(ip, e.previous_delta, delta);
    e.previous_delta = delta;

    if (delta64 == e.stride) {
      if (e.confidence < 7) ++e.confidence;
    } else {
      e.stride = delta64;
      e.confidence = 1;
    }

    const bool stride_ready = e.confidence >= 2;
    int degree = 0;
    if (stride_ready) {
      degree = 1;
      if (e.confidence >= 3 && e.utility >= 5) degree = 2;
      if (e.confidence >= 4 && e.utility >= 8) degree = 3;
    }

    int64_t prediction_delta = e.stride;
    int16_t correlated = 0;
    if (correlated_delta(ip, delta, correlated, 3))
      prediction_delta = correlated;
    else if (!stride_ready)
      degree = 0;

    uint64_t target_line = line;
    int16_t transition_key = delta;
    for (int distance = 1; distance <= degree; ++distance) {
      int64_t step = prediction_delta;
      if (distance > 1) {
        int16_t next_delta = 0;
        if (correlated_delta(ip, transition_key, next_delta, 3)) {
          step = next_delta;
          transition_key = next_delta;
        } else if (stride_ready) {
          step = e.stride;
          transition_key = static_cast<int16_t>(e.stride);
        } else {
          break;
        }
      } else {
        transition_key = static_cast<int16_t>(step);
      }

      uint64_t next_line;
      if (!make_target(target_line, step, next_line)) break;
      target_line = next_line;
      // The closest line is latency-sensitive; farther predictions are staged in L2.
      if (!issue_prefetch(target_line, distance == 1, index, e.generation)) break;
    }
  } else if (wide_delta != 0) {
    e.stride = 0;
    e.confidence = 0;
    e.previous_delta = 0;
  }

  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  process_eviction(evicted_addr);

  const uint64_t line = addr >> 6;
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.line != line || t.state == 0) return;
  if (prefetch) {
    if (t.state == 1 && t.fill_l1) t.state = 2;
  } else if (t.state == 1 && t.fill_l1) {
    // The demand fill arrived before the accepted L1 prefetch was observed.
    t.state = 3;
    t.stamp = operate_stamp;
  }
}