#include "pf_api.h"

namespace {
constexpr unsigned kPcCount = 512;
constexpr unsigned kTrackedCount = 1024;
constexpr int64_t kMaxStride = 4096;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t utility;
  uint8_t generation;
  uint8_t valid;
};

// state: 0 = unused, 1 = accepted/in flight, 2 = arrived in L1,
//        3 = demand-used.
struct TrackedEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner;
  uint8_t generation;
  uint8_t state;
};

PcEntry pc_table[kPcCount];
TrackedEntry tracked_table[kTrackedCount];
uint32_t operate_stamp;

unsigned pc_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) % kPcCount);
}

unsigned tracked_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) % kTrackedCount);
}

void adjust_utility(unsigned index, uint8_t generation, int delta) {
  PcEntry& e = pc_table[index];
  if (!e.valid || e.generation != generation) return;
  int value = static_cast<int>(e.utility) + delta;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  e.utility = static_cast<uint8_t>(value);
}

bool make_target(uint64_t line, int64_t stride, int distance, uint64_t& target) {
  const __int128 candidate = static_cast<__int128>(line) +
                             static_cast<__int128>(stride) * distance;
  if (candidate < 0 || candidate > static_cast<__int128>(UINT64_MAX >> 6))
    return false;
  target = static_cast<uint64_t>(candidate);
  // Avoid assuming that the next physical page is adjacent in the stream.
  return (target >> 6) == (line >> 6);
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

bool issue_prefetch(uint64_t line, unsigned owner, uint8_t generation) {
  if (is_tracked(line)) return true;
  if (prefetch_line(line << 6, 1) == 0) return false;

  TrackedEntry& t = tracked_table[tracked_index(line)];
  t.line = line;
  t.stamp = operate_stamp;
  t.owner = static_cast<uint16_t>(owner);
  t.generation = generation;
  t.state = 1;
  return true;
}

void note_demand(uint64_t line, bool useful, unsigned current_owner) {
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.line == line && t.state != 0) {
    if (useful) adjust_utility(t.owner, t.generation, 2);
    if (t.state == 1 && !useful) {
      // A demand arrived before the accepted prefetch filled L1.
      t.state = 0;
    } else {
      t.state = 3;
      t.stamp = operate_stamp;
    }
  } else if (useful) {
    PcEntry& e = pc_table[current_owner];
    if (e.valid) adjust_utility(current_owner, e.generation, 1);
  }
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  const uint64_t line = evicted_addr >> 6;
  TrackedEntry& t = tracked_table[tracked_index(line)];
  if (t.line != line || t.state == 0) return;
  if (t.state == 2) adjust_utility(t.owner, t.generation, -2);
  t.state = 0;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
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
    e.confidence = 0;
    e.utility = 8;
    e.generation = generation;
    e.valid = 1;
    return;
  }

  const __int128 wide_delta = static_cast<__int128>(line) -
                              static_cast<__int128>(e.last_line);
  if (wide_delta != 0 && wide_delta >= -kMaxStride &&
      wide_delta <= kMaxStride) {
    const int32_t delta = static_cast<int32_t>(wide_delta);

    if (delta == e.stride) {
      if (e.confidence < 7) ++e.confidence;
    } else {
      e.stride = delta;
      e.confidence = 1;
    }

    // Require a repeated stride before starting; grow lookahead only for a
    // consistently useful stream so speculative L1 traffic remains bounded.
    if (e.confidence >= 2) {
      int degree = 1;
      if (e.confidence >= 4 && e.utility >= 10) degree = 2;
      if (e.confidence >= 5 && e.utility >= 13) degree = 3;

      for (int distance = 1; distance <= degree; ++distance) {
        uint64_t target;
        if (!make_target(line, e.stride, distance, target)) break;
        if (!issue_prefetch(target, index, e.generation)) break;
      }
    }
  } else if (wide_delta != 0) {
    // Do not let large jumps train a misleading stride.
    e.stride = 0;
    e.confidence = 0;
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
    if (t.state == 1) {
      t.state = 2;
      t.stamp = operate_stamp;
    }
  } else if (t.state == 1) {
    // A demand fill raced with an accepted prefetch.
    t.state = 0;
  }
}