#include "pf_api.h"

namespace {
constexpr int kEntries = 512;
constexpr int kTrackedLines = 512;
constexpr int kRecentLines = 1024;

struct Entry {
  uint64_t ip;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  uint8_t utility;
  bool valid;
};

// state: 1 = accepted for L1, 2 = arrived in L1, 3 = used
struct TrackedLine {
  uint64_t line;
  uint64_t owner_ip;
  uint8_t state;
};

struct RecentRequest {
  uint64_t line;
  uint64_t stamp;
  bool valid;
};

Entry entries[kEntries];
TrackedLine tracked[kTrackedLines];
RecentRequest recent[kRecentLines];
uint64_t operate_stamp;

unsigned ip_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) % kEntries);
}

unsigned line_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) % kTrackedLines);
}

unsigned recent_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 13) ^ (line >> 27)) % kRecentLines);
}

void adjust_utility(uint64_t ip, int delta) {
  Entry &e = entries[ip_index(ip)];
  if (!e.valid || e.ip != ip) return;
  int value = static_cast<int>(e.utility) + delta;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  e.utility = static_cast<uint8_t>(value);
}

bool recently_requested(uint64_t line) {
  RecentRequest &r = recent[recent_index(line)];
  if (!r.valid || r.line != line) return false;
  if (operate_stamp - r.stamp > 96) {
    r.valid = false;
    return false;
  }
  return true;
}

void remember_request(uint64_t line) {
  RecentRequest &r = recent[recent_index(line)];
  r.line = line;
  r.stamp = operate_stamp;
  r.valid = true;
}

void note_demand(uint64_t line) {
  RecentRequest &r = recent[recent_index(line)];
  if (r.valid && r.line == line) r.valid = false;
}

bool make_target(uint64_t line, int64_t stride, int distance,
                 uint64_t &target) {
  const __int128 candidate = static_cast<__int128>(line) +
                             static_cast<__int128>(stride) * distance;
  if (candidate < 0 || candidate > static_cast<__int128>(UINT64_MAX))
    return false;
  target = static_cast<uint64_t>(candidate);
  return (target >> 6) == (line >> 6);  // Keep the prediction in this 4 KiB page.
}

void issue_prefetch(uint64_t target, bool fill_l1, uint64_t owner_ip) {
  if (recently_requested(target)) return;
  if (fill_l1) {
    TrackedLine &t = tracked[line_index(target)];
    if (t.line == target && t.state != 0) return;
  }
  if (prefetch_line(target << 6, fill_l1 ? 1 : 0) == 0) return;
  remember_request(target);
  if (fill_l1) {
    TrackedLine &t = tracked[line_index(target)];
    t.line = target;
    t.owner_ip = owner_ip;
    t.state = 1;
  }
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  const uint64_t line = evicted_addr >> 6;
  TrackedLine &t = tracked[line_index(line)];
  if (t.line != line || t.state == 0) return;
  if (t.state == 2) adjust_utility(t.owner_ip, -2);
  t.state = 0;
}
}

void pf_init() {
  memset(entries, 0, sizeof(entries));
  memset(tracked, 0, sizeof(tracked));
  memset(recent, 0, sizeof(recent));
  operate_stamp = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_stamp;
  const uint64_t line = addr >> 6;
  note_demand(line);

  if (useful_prefetch) {
    TrackedLine &t = tracked[line_index(line)];
    if (t.line == line && t.state != 0) {
      adjust_utility(t.owner_ip, 2);
      t.state = 3;
    } else {
      adjust_utility(ip, 1);
    }
  }

  Entry &e = entries[ip_index(ip)];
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

    if (e.confidence >= 2 && e.utility >= 3) {
      // Keep only the nearest prediction in L1; farther predictions remain in L2.
      uint64_t target;
      if (make_target(line, stride, 1, target))
        issue_prefetch(target, true, ip);

      const int l2_degree = e.utility >= 11 ? 3 : (e.utility >= 7 ? 2 : 1);
      for (int distance = 2; distance <= l2_degree; ++distance) {
        if (!make_target(line, stride, distance, target)) break;
        issue_prefetch(target, false, ip);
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
  if (prefetch) {
    if (t.line == line && t.state == 1) t.state = 2;
  } else if (t.line == line && t.state == 1) {
    // A demand fill raced with an accepted prefetch.
    t.state = 0;
  }
}