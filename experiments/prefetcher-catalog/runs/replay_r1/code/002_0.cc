#include "pf_api.h"

namespace {
constexpr unsigned kEntries = 512;
constexpr unsigned kTrackedLines = 512;

struct Entry {
  uint64_t ip;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t utility;
  bool valid;
};

// state: 1 = accepted/in flight, 2 = filled but not yet used, 3 = used
struct TrackedLine {
  uint64_t line;
  uint64_t owner_ip;
  uint8_t state;
};

Entry entries[kEntries];
TrackedLine tracked[kTrackedLines];

unsigned ip_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) % kEntries);
}

unsigned line_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) % kTrackedLines);
}

void adjust_utility(uint64_t ip, int delta) {
  Entry &e = entries[ip_index(ip)];
  if (!e.valid || e.ip != ip) return;
  int value = static_cast<int>(e.utility) + delta;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  e.utility = static_cast<uint8_t>(value);
}

int choose_degree(const Entry &e) {
  if (e.utility < 3) return 0;
  if (e.utility < 6) return 1;
  if (e.utility < 13) return 2;
  return 3;
}

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t &target) {
  const __int128 candidate = static_cast<__int128>(line) +
                             static_cast<__int128>(stride) * distance;
  if (candidate < 0 || candidate > static_cast<__int128>(UINT64_MAX >> 6))
    return false;
  target = static_cast<uint64_t>(candidate);
  return (target >> 6) == (line >> 6);
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  const uint64_t line = evicted_addr >> 6;
  TrackedLine &t = tracked[line_index(line)];
  if (t.line != line || t.state == 0) return;
  if (t.state == 2) adjust_utility(t.owner_ip, -1);
  t.state = 0;
}
}

void pf_init() {
  memset(entries, 0, sizeof(entries));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    TrackedLine &t = tracked[line_index(line)];
    if (t.line == line && t.state != 0) {
      adjust_utility(t.owner_ip, 2);
      t.state = 3;
    }
  }

  Entry &e = entries[ip_index(ip)];
  if (!e.valid || e.ip != ip) {
    e.ip = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.utility = 8;
    e.valid = true;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(e.last_line);
  if (difference != 0) {
    if (difference == e.stride) {
      if (e.confidence < 7) ++e.confidence;
    } else {
      e.stride = static_cast<int32_t>(difference);
      e.confidence = 1;
    }

    if (e.confidence >= 2) {
      const int degree = choose_degree(e);
      for (int d = 1; d <= degree; ++d) {
        uint64_t target;
        if (!make_target(line, e.stride, d, target)) break;

        TrackedLine &t = tracked[line_index(target)];
        if (t.line == target && t.state != 0) continue;
        if (prefetch_line(target << 6, 1) == 0) break;
        t.line = target;
        t.owner_ip = ip;
        t.state = 1;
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
  TrackedLine &t = tracked[line_index(line)];
  if (t.line != line || t.state == 0) return;
  if (prefetch) {
    if (t.state == 1) t.state = 2;
  } else if (t.state == 1) {
    // A demand fill raced with an accepted prefetch.
    t.state = 0;
  }
}