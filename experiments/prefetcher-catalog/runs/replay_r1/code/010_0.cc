#include "pf_api.h"

namespace {
constexpr unsigned kPcCount = 384;
constexpr unsigned kCorrelationCount = 512;
constexpr unsigned kTrackedCount = 384;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int64_t stride;
  int16_t previous_delta;
  uint8_t confidence;
  uint8_t utility;
  uint16_t generation;
  uint8_t valid;
};

struct CorrelationEntry {
  uint64_t ip;
  int16_t previous_delta;
  int16_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

// state: 1 = accepted/in flight, 2 = arrived in L1 and unused,
//        3 = demand reached the line.
struct TrackedEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner_index;
  uint16_t owner_generation;
  uint8_t state;
};

PcEntry pc_table[kPcCount];
CorrelationEntry correlation_table[kCorrelationCount];
TrackedEntry tracked_table[kTrackedCount];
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
                      uint8_t& confidence) {
  const CorrelationEntry& c = correlation_table[correlation_index(ip, previous)];
  if (!c.valid || c.ip != ip || c.previous_delta != previous || c.confidence < 2)
    return false;
  next = c.next_delta;
  confidence = c.confidence;
  return true;
}

bool make_target(uint64_t line, int64_t delta, uint64_t& target) {
  const __int128 candidate = static_cast<__int128>(line) + delta;
  const __int128 maximum = static_cast<__int128>(UINT64_MAX >> 6);
  if (candidate < 0 || candidate > maximum) return false;
  target = static_cast<uint64_t>(candidate);
  return true;
}

bool is_tracked(uint64_t line) {
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.state == 0 || t.line != line) return false;
  const uint32_t age = operate_stamp - t.stamp;
  if ((t.state == 1 && age > 256) || (t.state == 3 && age > 512)) {
    t.state = 0;
    return false;
  }
  return true;
}

bool issue_prefetch(uint64_t line, bool fill_l1, unsigned owner_index,
                    uint16_t owner_generation) {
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
    if (useful && t.state != 3)
      adjust_utility(t.owner_index, t.owner_generation, 2);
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
    e.confidence = 0;
    e.utility = 8;
    e.generation = generation;
    e.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(e.last_line);
  if (difference != 0 && difference >= -256 && difference <= 256) {
    const int16_t delta = static_cast<int16_t>(difference);

    if (e.previous_delta != 0)
      train_correlation(ip, e.previous_delta, delta);
    e.previous_delta = delta;

    if (difference == e.stride) {
      if (e.confidence < 7) ++e.confidence;
    } else {
      e.stride = difference;
      e.confidence = 1;
    }

    int64_t prediction = e.stride;
    uint8_t correlation_confidence = 0;
    int16_t correlated_next = 0;
    const bool correlation_ready =
        correlated_delta(ip, delta, correlated_next, correlation_confidence);
    const bool stride_ready = e.confidence >= 2;

    // Use correlated deltas when they are well established and stride behavior
    // is still weak; otherwise the stable per-PC stride remains the safer choice.
    if (correlation_ready && (!stride_ready ||
        (correlation_confidence >= 4 && e.confidence <= 2)))
      prediction = correlated_next;

    if (stride_ready || correlation_ready) {
      uint64_t target;
      const bool fill_l1 = e.utility >= 4;
      if (make_target(line, prediction, target)) {
        if (issue_prefetch(target, fill_l1, index, e.generation) &&
            stride_ready && e.confidence >= 3 && e.utility >= 10) {
          int64_t second_delta = e.stride;
          uint8_t second_confidence = 0;
          int16_t correlated_second = 0;
          if (correlated_delta(ip, static_cast<int16_t>(prediction),
                               correlated_second, second_confidence) &&
              second_confidence >= 3)
            second_delta = correlated_second;

          uint64_t second_target;
          if (make_target(target, second_delta, second_target) &&
              second_target != target)
            issue_prefetch(second_target, false, index, e.generation);
        }
      }
    }
  } else if (difference != 0) {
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
    t.state = 0;
  }
}