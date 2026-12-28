#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned TRACK_ENTRIES = 512;
constexpr int MAX_STRIDE = 4096;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t degree;
  uint8_t issued;
  uint8_t useful;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint16_t owner_index;
  uint8_t valid;
  uint8_t l1;
};

IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

unsigned ip_index(uint64_t ip) {
  return static_cast<unsigned>(mix64(ip >> 2) & (IP_ENTRIES - 1));
}

unsigned track_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line) & (TRACK_ENTRIES - 1));
}

bool tracked_line(uint64_t line) {
  const TrackEntry &t = tracked[track_index(line)];
  return t.valid && t.line == line;
}

void remember_request(uint64_t line, uint64_t owner_ip, unsigned owner_index, bool l1) {
  TrackEntry &t = tracked[track_index(line)];
  t.line = line;
  t.owner_ip = owner_ip;
  t.owner_index = static_cast<uint16_t>(owner_index);
  t.l1 = l1 ? 1 : 0;
  t.valid = 1;
}

void record_useful(uint64_t line) {
  TrackEntry &t = tracked[track_index(line)];
  if (!t.valid || t.line != line) return;
  if (t.l1 && t.owner_index < IP_ENTRIES) {
    IpEntry &owner = ip_table[t.owner_index];
    if (owner.valid && owner.tag == t.owner_ip && owner.useful < 255)
      ++owner.useful;
  }
  t.valid = 0;
}

void adapt_degree(IpEntry &e) {
  if (e.issued >= 16) {
    const unsigned pct = (100U * e.useful) / e.issued;
    if (pct >= 80) e.degree = 4;
    else if (pct >= 65) e.degree = 3;
    else if (pct >= 50) e.degree = 2;
    else e.degree = 1;
  }
  // Preserve a rolling estimate without allowing counters to saturate.
  if (e.issued >= 240) {
    e.issued = static_cast<uint8_t>(e.issued >> 1);
    e.useful = static_cast<uint8_t>(e.useful >> 1);
  }
}

bool same_page(uint64_t origin_line, int64_t candidate) {
  return candidate >= 0 &&
         (static_cast<uint64_t>(candidate) >> 6) == (origin_line >> 6);
}

void issue_predictions(IpEntry &e, unsigned owner_index, uint64_t ip,
                       uint64_t line, int32_t stride) {
  const int64_t base = static_cast<int64_t>(line);
  for (int distance = 1; distance <= e.degree; ++distance) {
    const int64_t candidate = base + static_cast<int64_t>(stride) * distance;
    if (!same_page(line, candidate)) break;
    const uint64_t target_line = static_cast<uint64_t>(candidate);
    if (tracked_line(target_line)) continue;

    // Keep near predictions in L1; put farther lookahead in L2 to limit L1 pollution.
    const bool fill_l1 = distance <= 2;
    if (prefetch_line(target_line << 6, fill_l1 ? 1 : 0) != 0) {
      remember_request(target_line, ip, owner_index, fill_l1);
      if (fill_l1 && e.issued < 255) {
        ++e.issued;
        adapt_degree(e);
      }
    }
  }
}
} // namespace

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) record_useful(line);
  else if (cache_hit) {
    TrackEntry &t = tracked[track_index(line)];
    if (t.valid && t.line == line) t.valid = 0;
  }

  const unsigned index = ip_index(ip);
  IpEntry &e = ip_table[index];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.degree = 3;
    e.issued = 0;
    e.useful = 0;
    e.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (difference < -MAX_STRIDE || difference > MAX_STRIDE) {
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    return;
  }

  const int32_t delta = static_cast<int32_t>(difference);
  if (delta == 0) {
    e.confidence = 0;
    e.stride = 0;
  } else if (delta == e.stride) {
    if (e.confidence < 3) ++e.confidence;
  } else {
    e.stride = delta;
    e.confidence = 1;
  }

  if (delta != 0 && e.confidence >= 2)
    issue_predictions(e, index, ip, line, delta);

  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry &old = tracked[track_index(evicted_line)];
    if (old.valid && old.line == evicted_line) old.valid = 0;
  }

  // Keep prefetched targets for usefulness feedback; ordinary fills mean the
  // line arrived through demand and should no longer suppress future requests.
  if (!prefetch) {
    TrackEntry &t = tracked[track_index(line)];
    if (t.valid && t.line == line) t.valid = 0;
  }
}