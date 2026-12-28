#include "pf_api.h"

namespace {
constexpr unsigned kEntryCount = 512;
constexpr unsigned kTrackedCount = 1024;

struct Entry {
  uint64_t ip;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t utility;
  uint8_t generation;
  uint8_t valid;
};

// state: 1 = accepted/in flight, 2 = filled in L1 but not yet used,
//        3 = demand-used.
struct TrackedLine {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner_index;
  uint8_t owner_generation;
  uint8_t state;
};

Entry entries[kEntryCount];
TrackedLine tracked[kTrackedCount];
uint32_t operate_stamp;

unsigned ip_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) % kEntryCount);
}

unsigned line_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) % kTrackedCount);
}

void adjust_utility(unsigned index, uint8_t generation, int delta) {
  Entry& e = entries[index];
  if (!e.valid || e.generation != generation) return;
  int value = static_cast<int>(e.utility) + delta;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  e.utility = static_cast<uint8_t>(value);
}

int choose_degree(const Entry& e) {
  if (e.utility < 3) return 0;
  if (e.utility < 7) return 1;
  if (e.utility < 11) return 2;
  if (e.confidence >= 5 && e.utility >= 13) return 4;
  return 3;
}

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t& target) {
  const int64_t candidate = static_cast<int64_t>(line) +
                            static_cast<int64_t>(stride) * distance;
  if (candidate < 0 || static_cast<uint64_t>(candidate) > (UINT64_MAX >> 6))
    return false;
  target = static_cast<uint64_t>(candidate);
  return (target >> 6) == (line >> 6);
}

bool is_tracked(uint64_t line) {
  TrackedLine& t = tracked[line_index(line)];
  if (t.state == 0 || t.line != line) return false;

  const uint32_t age = operate_stamp - t.stamp;
  if ((t.state == 1 && age > 512) || (t.state == 3 && age > 256)) {
    t.state = 0;
    return false;
  }
  return true;
}

bool issue_prefetch(uint64_t line, unsigned owner_index,
                    uint8_t owner_generation) {
  if (is_tracked(line)) return true;
  if (prefetch_line(line << 6, 1) == 0) return false;

  TrackedLine& t = tracked[line_index(line)];
  t.line = line;
  t.stamp = operate_stamp;
  t.owner_index = static_cast<uint16_t>(owner_index);
  t.owner_generation = owner_generation;
  t.state = 1;
  return true;
}

void note_demand(uint64_t line) {
  TrackedLine& t = tracked[line_index(line)];
  if (t.line != line || t.state == 0) return;

  if (t.state == 1) {
    // The demand reached the line before the prefetch fill was reported.
    t.state = 0;
  } else if (t.state == 2) {
    // A non-useful demand means this tracked fill did not earn a useful-hit
    // notification; retire it rather than penalizing it later as an eviction.
    t.state = 0;
  }
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  const uint64_t line = evicted_addr >> 6;
  TrackedLine& t = tracked[line_index(line)];
  if (t.line != line || t.state == 0) return;
  if (t.state == 2)
    adjust_utility(t.owner_index, t.owner_generation, -2);
  t.state = 0;
}

void note_useful(uint64_t line, unsigned current_index) {
  TrackedLine& t = tracked[line_index(line)];
  if (t.line == line && t.state != 0) {
    adjust_utility(t.owner_index, t.owner_generation, 2);
    t.state = 3;
    t.stamp = operate_stamp;
  } else {
    // The tracking slot may have collided with another outstanding line.
    Entry& e = entries[current_index];
    if (e.valid) adjust_utility(current_index, e.generation, 1);
  }
}
}

void pf_init() {
  memset(entries, 0, sizeof(entries));
  memset(tracked, 0, sizeof(tracked));
  operate_stamp = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_stamp;

  const uint64_t line = addr >> 6;
  const unsigned index = ip_index(ip);
  if (useful_prefetch)
    note_useful(line, index);
  else
    note_demand(line);

  Entry& e = entries[index];
  if (!e.valid || e.ip != ip) {
    const uint8_t next_generation = static_cast<uint8_t>(e.generation + 1);
    e.ip = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.utility = 8;
    e.generation = next_generation;
    e.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(e.last_line);
  if (difference != 0) {
    // Ignore extreme jumps: they are usually phase changes or unrelated
    // accesses, and are poor candidates for multi-line lookahead.
    if (difference < -256 || difference > 256) {
      e.stride = 0;
      e.confidence = 0;
    } else {
      const int32_t stride = static_cast<int32_t>(difference);
      if (stride == e.stride) {
        if (e.confidence < 7) ++e.confidence;
      } else {
        e.stride = stride;
        e.confidence = 1;
      }

      if (e.confidence >= 2) {
        const int degree = choose_degree(e);
        uint64_t target;
        for (int distance = 1; distance <= degree; ++distance) {
          if (!make_target(line, e.stride, distance, target)) break;
          if (!issue_prefetch(target, index, e.generation)) break;
        }
      }
    }
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  process_eviction(evicted_addr);

  const uint64_t line = addr >> 6;
  TrackedLine& t = tracked[line_index(line)];
  if (t.line != line || t.state == 0) return;

  if (prefetch) {
    if (t.state == 1) t.state = 2;
  } else if (t.state == 1) {
    // A demand fill raced with an accepted prefetch.
    t.state = 0;
  }
}