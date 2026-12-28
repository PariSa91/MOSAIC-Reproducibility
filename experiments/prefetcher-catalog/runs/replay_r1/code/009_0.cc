#include "pf_api.h"

namespace {
constexpr unsigned kPcEntries = 512;
constexpr unsigned kCorrelationEntries = 256;
constexpr unsigned kTrackedEntries = 512;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t stride;
  int16_t previous_delta;
  uint8_t confidence;
  uint8_t utility;
  uint8_t generation;
  uint8_t valid;
};

// Maps (load PC, previous delta) to the delta observed next.
struct CorrelationEntry {
  uint64_t ip;
  int16_t previous_delta;
  int16_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

// state: 1 = accepted/in flight, 2 = filled in L1 and not yet used,
//        3 = demand-used. L2-only requests may remain in state 1 until demand.
struct TrackedEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner_index;
  uint8_t owner_generation;
  uint8_t state;
};

PcEntry pc_table[kPcEntries];
CorrelationEntry correlation_table[kCorrelationEntries];
TrackedEntry tracked_table[kTrackedEntries];
uint32_t operate_stamp;

unsigned pc_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) % kPcEntries);
}

unsigned correlation_index(uint64_t ip, int16_t delta) {
  const uint64_t d = static_cast<uint16_t>(delta);
  return static_cast<unsigned>((ip ^ (ip >> 17) ^ (d * 0x9e3779b97f4a7c15ULL)) %
                               kCorrelationEntries);
}

unsigned tracked_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) %
                               kTrackedEntries);
}

void adjust_utility(unsigned index, uint8_t generation, int amount) {
  PcEntry& e = pc_table[index];
  if (!e.valid || e.generation != generation) return;
  int value = static_cast<int>(e.utility) + amount;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  e.utility = static_cast<uint8_t>(value);
}

void train_correlation(uint64_t ip, int16_t previous, int16_t next) {
  const unsigned index = correlation_index(ip, previous);
  CorrelationEntry& c = correlation_table[index];
  if (!c.valid || c.ip != ip || c.previous_delta != previous) {
    c.ip = ip;
    c.previous_delta = previous;
    c.next_delta = next;
    c.confidence = 1;
    c.valid = 1;
    return;
  }
  if (c.next_delta == next) {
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
  const __int128 max_line = static_cast<__int128>(~uint64_t(0) >> 6);
  if (candidate < 0 || candidate > max_line) return false;
  target = static_cast<uint64_t>(candidate);
  return true;
}

bool is_tracked(uint64_t line) {
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.state == 0 || t.line != line) return false;
  const uint32_t age = operate_stamp - t.stamp;
  if ((t.state == 1 && age > 512) || (t.state == 3 && age > 256)) {
    t.state = 0;
    return false;
  }
  return true;
}

bool issue_prefetch(uint64_t line, bool fill_l1, unsigned owner_index,
                    uint8_t owner_generation) {
  if (is_tracked(line)) return true;
  if (prefetch_line(line << 6, fill_l1 ? 1 : 0) == 0) return false;

  TrackedEntry& t = tracked_table[tracked_index(line)];
  t.line = line;
  t.stamp = operate_stamp;
  t.owner_index = static_cast<uint16_t>(owner_index);
  t.owner_generation = owner_generation;
  t.state = 1;
  return true;
}

void note_demand(uint64_t line, bool useful, unsigned current_index) {
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.line == line && t.state != 0) {
    if (useful) {
      adjust_utility(t.owner_index, t.owner_generation, 2);
      t.state = 3;
      t.stamp = operate_stamp;
    } else if (t.state == 1) {
      // The demand arrived before the accepted request was observed filling L1.
      t.state = 0;
    }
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
    e.confidence = 0;
    e.utility = 8;
    e.generation = generation;
    e.valid = 1;
    return;
  }

  const __int128 difference = static_cast<__int128>(line) -
                              static_cast<__int128>(e.last_line);
  if (difference != 0 && difference >= -256 && difference <= 256) {
    const int32_t delta = static_cast<int32_t>(difference);

    if (e.previous_delta != 0)
      train_correlation(ip, e.previous_delta, static_cast<int16_t>(delta));
    e.previous_delta = static_cast<int16_t>(delta);

    if (delta == e.stride) {
      if (e.confidence < 7) ++e.confidence;
    } else {
      e.stride = delta;
      e.confidence = 1;
    }

    int degree = 0;
    const bool stride_ready = e.confidence >= 2;
    int16_t first_correlated = 0;
    const bool correlation_ready = correlated_delta(ip, static_cast<int16_t>(delta),
                                                     first_correlated);
    if (stride_ready || correlation_ready) {
      degree = 1;
      if (e.utility >= 5 && (e.confidence >= 3 || correlation_ready)) degree = 2;
      if (e.utility >= 11 && e.confidence >= 4) degree = 3;
    }

    uint64_t target_line = line;
    int16_t previous_prediction_delta = static_cast<int16_t>(delta);
    for (int distance = 1; distance <= degree; ++distance) {
      int64_t prediction_delta;
      int16_t correlated = 0;
      if (correlated_delta(ip, previous_prediction_delta, correlated)) {
        prediction_delta = correlated;
      } else if (stride_ready) {
        prediction_delta = e.stride;
      } else {
        break;
      }

      if (!make_target(target_line, prediction_delta, target_line)) break;
      // Keep requests per access low. The closest line is latency-sensitive;
      // farther predictions are staged in L2 to reduce L1 replacement pressure.
      if (!issue_prefetch(target_line, distance == 1, index, e.generation)) break;
      previous_prediction_delta = static_cast<int16_t>(prediction_delta);
    }
  } else if (difference != 0) {
    // Reject implausibly large jumps rather than learning a misleading stride.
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
    if (t.state == 1) t.state = 2;
  } else if (t.state == 1) {
    // A demand fill raced with an accepted prefetch.
    t.state = 0;
  }
}