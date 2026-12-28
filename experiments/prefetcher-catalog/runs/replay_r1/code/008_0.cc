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

// state: 1 = L1 request in flight, 2 = filled in L1 and not yet used,
//        3 = demand-used, 4 = L2-only request in flight.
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

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t& target) {
  const __int128 candidate = static_cast<__int128>(line) +
                             static_cast<__int128>(stride) * distance;
  if (candidate < 0 || candidate > static_cast<__int128>(UINT64_MAX >> 6))
    return false;
  target = static_cast<uint64_t>(candidate);
  return (target >> 6) == (line >> 6);
}

TrackedLine& tracked_line(uint64_t line) {
  return tracked[line_index(line)];
}

bool tracked_is_live(TrackedLine& t, uint64_t line) {
  if (t.state == 0 || t.line != line) return false;
  const uint32_t age = operate_stamp - t.stamp;
  if ((t.state == 1 || t.state == 4) && age > 512) {
    t.state = 0;
    return false;
  }
  if (t.state == 3 && age > 256) {
    t.state = 0;
    return false;
  }
  return true;
}

// Returns true if the target was already tracked or a request was accepted.
// A live hash collision is conservatively treated as a reason not to issue.
bool issue_prefetch(uint64_t line, bool fill_l1, unsigned owner_index,
                    uint8_t owner_generation) {
  TrackedLine& t = tracked_line(line);
  if (tracked_is_live(t, line)) return true;
  if (t.state != 0 && tracked_is_live(t, t.line)) return false;

  if (prefetch_line(line << 6, fill_l1 ? 1 : 0) == 0) return false;
  t.line = line;
  t.stamp = operate_stamp;
  t.owner_index = static_cast<uint16_t>(owner_index);
  t.owner_generation = owner_generation;
  t.state = fill_l1 ? 1 : 4;
  return true;
}

void note_demand(uint64_t line, bool useful, unsigned current_index) {
  TrackedLine& t = tracked_line(line);
  if (t.line == line && t.state != 0) {
    if (useful) {
      adjust_utility(t.owner_index, t.owner_generation, 2);
      t.state = 3;
      t.stamp = operate_stamp;
    } else if (t.state == 1 || t.state == 2 || t.state == 4) {
      // The demand arrived before a tracked prefetch could be credited as useful.
      t.state = 0;
    }
  } else if (useful) {
    // The tracker can be displaced by a hash collision while the line is resident.
    Entry& e = entries[current_index];
    if (e.valid) adjust_utility(current_index, e.generation, 1);
  }
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  const uint64_t line = evicted_addr >> 6;
  TrackedLine& t = tracked_line(line);
  if (t.line != line || t.state == 0) return;
  if (t.state == 2)
    adjust_utility(t.owner_index, t.owner_generation, -2);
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

  const __int128 difference = static_cast<__int128>(line) -
                              static_cast<__int128>(e.last_line);
  if (difference != 0) {
    if (difference < -4096 || difference > 4096) {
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

      if (e.confidence >= 2 && e.utility >= 3) {
        uint64_t target;
        if (make_target(line, e.stride, 1, target))
          issue_prefetch(target, true, index, e.generation);

        // Farther predictions go to L2 only for PCs with positive feedback.
        if (e.confidence >= 3 && e.utility >= 9 &&
            make_target(line, e.stride, 2, target)) {
          issue_prefetch(target, false, index, e.generation);
        }
        if (e.confidence >= 5 && e.utility >= 13 &&
            make_target(line, e.stride, 3, target)) {
          issue_prefetch(target, false, index, e.generation);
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
  TrackedLine& t = tracked_line(line);
  if (t.line != line || t.state == 0) return;
  if (prefetch) {
    if (t.state == 1) t.state = 2;
  } else if (t.state == 1 || t.state == 4) {
    // A demand fill raced with an accepted prefetch.
    t.state = 0;
  }
}