#include "pf_api.h"

namespace {
constexpr unsigned kEntryCount = 1024;
constexpr unsigned kTrackedCount = 2048;

struct Entry {
  uint64_t ip;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  uint8_t utility;
  bool valid;
};

// state: 1 = accepted/in flight, 2 = filled in L1, 3 = demand-used
struct TrackedLine {
  uint64_t line;
  uint64_t owner_ip;
  uint64_t stamp;
  uint8_t state;
};

Entry entries[kEntryCount];
TrackedLine tracked[kTrackedCount];
uint64_t operate_stamp;

unsigned entry_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) % kEntryCount);
}

unsigned tracked_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) % kTrackedCount);
}

Entry* find_entry(uint64_t ip) {
  Entry& e = entries[entry_index(ip)];
  return e.valid && e.ip == ip ? &e : nullptr;
}

void adjust_utility(uint64_t ip, int delta) {
  Entry* e = find_entry(ip);
  if (e == nullptr) return;
  int value = static_cast<int>(e->utility) + delta;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  e->utility = static_cast<uint8_t>(value);
}

bool make_target(uint64_t line, int64_t stride, int distance, uint64_t& target) {
  const __int128 candidate = static_cast<__int128>(line) +
                             static_cast<__int128>(stride) * distance;
  if (candidate < 0 || candidate > static_cast<__int128>(UINT64_MAX >> 6))
    return false;
  target = static_cast<uint64_t>(candidate);
  return (target >> 6) == (line >> 6);
}

TrackedLine& tracked_line(uint64_t line) {
  return tracked[tracked_index(line)];
}

bool already_tracked(uint64_t line) {
  TrackedLine& t = tracked_line(line);
  if (t.state == 0 || t.line != line) return false;
  // Retire stale accepted requests that never generated an L1 fill or demand.
  if (t.state == 1 && operate_stamp - t.stamp > 256) {
    t.state = 0;
    return false;
  }
  return true;
}

void issue_prefetch(uint64_t line, bool fill_l1, uint64_t owner_ip) {
  if (already_tracked(line)) return;
  if (prefetch_line(line << 6, fill_l1 ? 1 : 0) == 0) return;

  TrackedLine& t = tracked_line(line);
  t.line = line;
  t.owner_ip = owner_ip;
  t.stamp = operate_stamp;
  t.state = 1;
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  const uint64_t line = evicted_addr >> 6;
  TrackedLine& t = tracked_line(line);
  if (t.line != line || t.state == 0) return;
  if (t.state == 2) adjust_utility(t.owner_ip, -2);
  t.state = 0;
}

void note_demand(uint64_t line, bool useful_prefetch, uint64_t current_ip) {
  TrackedLine& t = tracked_line(line);
  if (t.line == line && t.state != 0) {
    if (useful_prefetch) {
      adjust_utility(t.owner_ip, 2);
      t.state = 3;
      t.stamp = operate_stamp;
    } else if (t.state == 1) {
      // A demand reached the line before the accepted request was observed filling L1.
      t.state = 0;
    }
  } else if (useful_prefetch) {
    // The tracker may have been displaced by another outstanding line.
    adjust_utility(current_ip, 1);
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
  note_demand(line, useful_prefetch != 0, ip);

  Entry& e = entries[entry_index(ip)];
  if (!e.valid || e.ip != ip) {
    e.ip = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.utility = 7;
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

    if (e.confidence >= 2) {
      uint64_t target;
      // The closest prediction is the most time-sensitive and least speculative.
      if (make_target(line, stride, 1, target))
        issue_prefetch(target, true, ip);

      // Put farther predictions in L2 to reduce L1 replacement pressure.
      if (e.confidence >= 3 && e.utility >= 6) {
        const int l2_degree = e.utility >= 11 ? 3 : 2;
        for (int distance = 2; distance <= l2_degree; ++distance) {
          if (!make_target(line, stride, distance, target)) break;
          issue_prefetch(target, false, ip);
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
  } else if (t.state == 1) {
    // The demand fill won the race with an accepted prefetch.
    t.state = 0;
  }
}