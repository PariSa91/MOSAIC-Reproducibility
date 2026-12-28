#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 2048;
constexpr unsigned TRACK_ENTRIES = 4096;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 5;
constexpr int INITIAL_DEGREE = 3;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t last_stride;
  uint8_t confidence;
  uint8_t degree;
  uint8_t valid;
};

// Tracks accepted L1 prefetches so repeated predictions can be suppressed and
// unused prefetched lines can provide negative feedback when evicted.
struct TrackedLine {
  uint64_t line;
  uint64_t owner_ip;
  uint16_t owner_index;
  uint8_t state; // 0 empty, 1 request pending, 2 filled in L1
  uint8_t used;
};

IpEntry ip_table[IP_ENTRIES];
TrackedLine tracked[TRACK_ENTRIES];

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

unsigned ip_index(uint64_t ip) {
  return static_cast<unsigned>(mix64(ip >> 2) % IP_ENTRIES);
}

unsigned line_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line) % TRACK_ENTRIES);
}

TrackedLine *find_tracked(uint64_t line) {
  TrackedLine &t = tracked[line_index(line)];
  return (t.state != 0 && t.line == line) ? &t : nullptr;
}

void adjust_degree(uint16_t index, uint64_t owner_ip, int change) {
  if (index >= IP_ENTRIES) return;
  IpEntry &e = ip_table[index];
  if (!e.valid || e.tag != owner_ip) return;
  int d = static_cast<int>(e.degree) + change;
  if (d < MIN_DEGREE) d = MIN_DEGREE;
  if (d > MAX_DEGREE) d = MAX_DEGREE;
  e.degree = static_cast<uint8_t>(d);
}

bool same_page(uint64_t origin, int64_t candidate) {
  return candidate >= 0 &&
         (static_cast<uint64_t>(candidate) >> 6) == (origin >> 6);
}

void issue_predictions(uint64_t line, int64_t stride, IpEntry &e,
                       unsigned owner_index) {
  const int64_t base = static_cast<int64_t>(line);
  for (int distance = 1; distance <= static_cast<int>(e.degree); ++distance) {
    // Physical addresses supported by ChampSim fit in signed 64-bit range.
    const int64_t candidate = base + stride * distance;
    if (!same_page(line, candidate)) break;

    const uint64_t target = static_cast<uint64_t>(candidate);
    if (find_tracked(target) != nullptr) continue;
    if (prefetch_line(target << 6, 1) == 0) break;

    TrackedLine &t = tracked[line_index(target)];
    t.line = target;
    t.owner_ip = e.tag;
    t.owner_index = static_cast<uint16_t>(owner_index);
    t.state = 1;
    t.used = 0;
  }
}
} // namespace

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  if (useful_prefetch) {
    TrackedLine *t = find_tracked(line);
    if (t != nullptr && !t->used) {
      t->used = 1;
      adjust_degree(t->owner_index, t->owner_ip, 1);
    }
  }

  const unsigned idx = ip_index(ip);
  IpEntry &e = ip_table[idx];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.last_stride = 0;
    e.confidence = 0;
    e.degree = INITIAL_DEGREE;
    e.valid = 1;
    return;
  }

  const int64_t diff = static_cast<int64_t>(line) -
                       static_cast<int64_t>(e.last_line);
  // Avoid training on implausibly large jumps and protect arithmetic below.
  if (diff > 32767 || diff < -32767) {
    e.last_line = line;
    e.last_stride = 0;
    e.confidence = 0;
    return;
  }

  if (diff == 0) {
    e.last_stride = 0;
    e.confidence = 0;
  } else {
    if (diff == e.last_stride) {
      if (e.confidence < 3) ++e.confidence;
    } else {
      e.confidence = 1;
    }
    e.last_stride = diff;
    if (e.confidence >= 2)
      issue_predictions(line, diff, e, idx);
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackedLine *old = find_tracked(evicted_line);
    if (old != nullptr) {
      if (old->state == 2 && !old->used)
        adjust_degree(old->owner_index, old->owner_ip, -1);
      old->state = 0;
    }
  }

  const uint64_t line = addr >> 6;
  TrackedLine *t = find_tracked(line);
  if (prefetch) {
    if (t != nullptr) t->state = 2;
  } else if (t != nullptr) {
    // A non-prefetch fill supersedes any stale tracking for this address.
    t->state = 0;
  }
}