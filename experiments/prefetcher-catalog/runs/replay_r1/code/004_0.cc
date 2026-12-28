#include "pf_api.h"

namespace {
constexpr unsigned kEntryCount = 512;
constexpr unsigned kTrackedCount = 512;

struct Entry {
  uint64_t ip;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  uint8_t utility;
  uint16_t generation;
  bool valid;
};

// state: 1 = accepted/in flight, 2 = arrived in L1 but not used,
//        3 = demand reached the line (or it was already useful).
struct TrackedLine {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner_index;
  uint16_t owner_generation;
  uint8_t state;
  uint8_t fill_l1;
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

void adjust_utility(unsigned index, uint16_t generation, int delta) {
  Entry& e = entries[index];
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
  return (target >> 6) == (line >> 6);
}

bool target_is_tracked(uint64_t line) {
  TrackedLine& t = tracked[line_index(line)];
  if (t.state == 0 || t.line != line) return false;
  const uint32_t age = operate_stamp - t.stamp;
  // Retire requests that never generated a fill/demand, and old demand-marked
  // requests for which no L1 eviction feedback is expected.
  if ((t.state == 1 && age > 256) || (t.state == 3 && age > 128)) {
    t.state = 0;
    return false;
  }
  return true;
}

bool issue_prefetch(uint64_t line, bool fill_l1, unsigned owner_index,
                    uint16_t owner_generation) {
  if (target_is_tracked(line)) return true;
  if (prefetch_line(line << 6, fill_l1 ? 1 : 0) == 0) return false;

  TrackedLine& t = tracked[line_index(line)];
  t.line = line;
  t.stamp = operate_stamp;
  t.owner_index = static_cast<uint16_t>(owner_index);
  t.owner_generation = owner_generation;
  t.state = 1;
  t.fill_l1 = fill_l1 ? 1 : 0;
  return true;
}

void note_demand(uint64_t line, bool useful, unsigned current_index) {
  TrackedLine& t = tracked[line_index(line)];
  if (t.line == line && t.state != 0) {
    if (useful) {
      adjust_utility(t.owner_index, t.owner_generation, 2);
      t.state = 3;
      t.stamp = operate_stamp;
    } else if (t.state == 1) {
      // A demand got here before the accepted request was observed filling L1.
      t.state = 3;
      t.stamp = operate_stamp;
    } else if (t.state == 2) {
      // Normally the first demand to this line is reported as useful_prefetch.
      t.state = 0;
    }
  } else if (useful) {
    // The line tracker may have been displaced by another outstanding request.
    Entry& e = entries[current_index];
    if (e.valid) adjust_utility(current_index, e.generation, 1);
  }
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  const uint64_t line = evicted_addr >> 6;
  TrackedLine& t = tracked[line_index(line)];
  if (t.line != line || t.state == 0) return;
  if (t.state == 2) adjust_utility(t.owner_index, t.owner_generation, -2);
  t.state = 0;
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
  note_demand(line, useful_prefetch != 0, index);

  Entry& e = entries[index];
  if (!e.valid || e.ip != ip) {
    e.ip = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.utility = 8;
    ++e.generation;
    e.valid = true;
    return;
  }

  const int64_t stride = static_cast<int64_t>(line) -
                         static_cast<int64_t>(e.last_line);
  if (stride != 0) {
    if (stride == e.stride) {
      if (e.confidence < 7) ++e.confidence;
    } else {
      e.stride = stride;
      e.confidence = 1;
    }

    if (e.confidence >= 2 && e.utility >= 3) {
      int degree = 1;
      if (e.confidence >= 3) degree = 2;
      if (e.confidence >= 4) degree = 3;
      if (e.confidence >= 6) degree = 4;
      if (e.utility < 6) degree = 1;

      uint64_t target;
      for (int distance = 1; distance <= degree; ++distance) {
        if (!make_target(line, stride, distance, target)) break;
        // The closest target is time-sensitive; farther targets stay in L2
        // unless feedback indicates that this PC tolerates more L1 occupancy.
        const bool fill_l1 = (distance == 1) ||
                             (distance == 2 && e.utility >= 13 &&
                              e.confidence >= 4);
        if (!issue_prefetch(target, fill_l1, index, e.generation)) break;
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
    if (t.state == 1 && t.fill_l1) t.state = 2;
  } else if (t.state == 1 && t.fill_l1) {
    // A demand fill raced with an accepted L1 prefetch.
    t.state = 3;
    t.stamp = operate_stamp;
  }
}