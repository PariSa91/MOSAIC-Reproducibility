#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned TRACK_ENTRIES = 512;
constexpr int MAX_DEGREE = 4;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_ABS_STRIDE = 63;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t degree;
  uint8_t outcomes;
  uint8_t useful_outcomes;
  uint8_t valid;
};

// State: 0 = empty, 1 = prefetch pending, 2 = resident and not yet used,
// 3 = demand has used the prefetched line.
struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint8_t state;
};

IpEntry ip_table[IP_ENTRIES];
TrackEntry track_table[TRACK_ENTRIES];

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

unsigned track_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line) % TRACK_ENTRIES);
}

TrackEntry *find_tracked(uint64_t line) {
  TrackEntry &t = track_table[track_index(line)];
  return (t.state != 0 && t.line == line) ? &t : nullptr;
}

void record_outcome(uint64_t owner_ip, bool useful) {
  IpEntry &e = ip_table[ip_index(owner_ip)];
  if (!e.valid || e.tag != owner_ip) return;

  if (e.outcomes < 255) ++e.outcomes;
  if (useful && e.useful_outcomes < 255) ++e.useful_outcomes;

  if (e.outcomes >= 8) {
    if (e.useful_outcomes * 4 >= e.outcomes * 3 && e.degree < MAX_DEGREE)
      ++e.degree;
    else if (e.useful_outcomes * 3 < e.outcomes && e.degree > MIN_DEGREE)
      --e.degree;
    e.outcomes = 0;
    e.useful_outcomes = 0;
  }
}

void issue_stride_prefetches(uint64_t line, uint64_t ip, IpEntry &e) {
  const uint64_t page = line >> 6;
  for (int d = 1; d <= e.degree; ++d) {
    const int64_t candidate_signed = static_cast<int64_t>(line) +
                                     static_cast<int64_t>(e.stride) * d;
    if (candidate_signed < 0) break;
    const uint64_t candidate = static_cast<uint64_t>(candidate_signed);
    if ((candidate >> 6) != page) break;
    if (find_tracked(candidate) != nullptr) continue;

    if (prefetch_line(candidate << 6, 1) == 0) break;
    TrackEntry &t = track_table[track_index(candidate)];
    t.line = candidate;
    t.owner_ip = ip;
    t.state = 1;
  }
}
} // namespace

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(track_table, 0, sizeof(track_table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  if (useful_prefetch) {
    TrackEntry *t = find_tracked(line);
    if (t != nullptr) {
      record_outcome(t->owner_ip, true);
      t->state = 3;
    }
  }

  IpEntry &e = ip_table[ip_index(ip)];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.degree = 3;
    e.outcomes = 0;
    e.useful_outcomes = 0;
    e.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(e.last_line);
  e.last_line = line;
  if (difference == 0 || difference > MAX_ABS_STRIDE ||
      difference < -MAX_ABS_STRIDE) {
    e.confidence = 0;
    return;
  }

  const int32_t stride = static_cast<int32_t>(difference);
  if (stride == e.stride) {
    if (e.confidence < 3) ++e.confidence;
  } else {
    e.stride = stride;
    e.confidence = 1;
  }

  if (e.confidence >= 2)
    issue_stride_prefetches(line, ip, e);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry *old = find_tracked(evicted_line);
    if (old != nullptr) {
      if (old->state == 2) record_outcome(old->owner_ip, false);
      old->state = 0;
    }
  }

  const uint64_t line = addr >> 6;
  TrackEntry *t = find_tracked(line);
  if (t != nullptr) {
    if (prefetch) {
      if (t->state != 3) t->state = 2;
    } else {
      // A demand fill raced with or superseded the tracked prefetch.
      t->state = 0;
    }
  }
}