#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned CORR_ENTRIES = 256;
constexpr unsigned TRACK_BUCKETS = 480;
constexpr unsigned TRACK_ENTRIES = TRACK_BUCKETS * 2;
constexpr int MAX_DELTA = 32767;
constexpr uint16_t NO_OWNER = 0xffff;

struct IpHistory {
  uint64_t tag;
  uint64_t last_line;
  int16_t d1;
  int16_t d2;
  uint8_t valid;
  uint8_t count;
  uint8_t stride_confidence;
  uint8_t score;
};

struct CorrEntry {
  uint64_t key;
  int16_t next_delta;
  uint8_t confidence;
  uint8_t valid;
  uint32_t padding;
};

// state: 1 = accepted request pending, 2 = prefetched line resident,
//        3 = ordinary demand-resident line.
struct TrackedLine {
  uint64_t line;
  uint32_t age;
  uint16_t owner;
  uint8_t state;
  uint8_t valid;
};

static_assert(sizeof(IpHistory) == 24, "unexpected history entry size");
static_assert(sizeof(CorrEntry) == 16, "unexpected correlation entry size");
static_assert(sizeof(TrackedLine) == 16, "unexpected tracking entry size");

IpHistory histories[IP_ENTRIES];
CorrEntry correlations[CORR_ENTRIES];
TrackedLine tracked[TRACK_ENTRIES];
uint32_t operation_count;
static_assert(sizeof(histories) + sizeof(correlations) + sizeof(tracked) +
                  sizeof(operation_count) <= 32768,
              "metadata budget exceeded");

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

uint64_t context_key(uint64_t ip, int16_t older, int16_t newer) {
  const uint64_t deltas =
      (static_cast<uint64_t>(static_cast<uint16_t>(older)) << 16) |
      static_cast<uint16_t>(newer);
  return mix64(ip ^ mix64(deltas + 0x9e3779b97f4a7c15ULL));
}

void adjust_score(uint16_t owner, bool useful) {
  if (owner >= IP_ENTRIES)
    return;
  IpHistory &h = histories[owner];
  if (!h.valid)
    return;
  if (useful) {
    if (h.score < 7)
      ++h.score;
  } else if (h.score > 0) {
    --h.score;
  }
}

void train(uint64_t key, int16_t delta) {
  CorrEntry &entry = correlations[key % CORR_ENTRIES];
  if (!entry.valid || entry.key != key) {
    entry.key = key;
    entry.next_delta = delta;
    entry.confidence = 1;
    entry.valid = 1;
    return;
  }
  if (entry.next_delta == delta) {
    if (entry.confidence < 3)
      ++entry.confidence;
  } else {
    entry.next_delta = delta;
    entry.confidence = 1;
  }
}

bool predict(uint64_t key, int16_t &delta, uint8_t &confidence) {
  const CorrEntry &entry = correlations[key % CORR_ENTRIES];
  if (!entry.valid || entry.key != key)
    return false;
  delta = entry.next_delta;
  confidence = entry.confidence;
  return true;
}

bool add_delta(uint64_t base, int32_t delta, uint64_t &result) {
  if (delta == 0 || delta > MAX_DELTA || delta < -MAX_DELTA)
    return false;
  if (delta > 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (base > UINT64_MAX - amount)
      return false;
    result = base + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-delta);
    if (base < amount)
      return false;
    result = base - amount;
  }
  return result != base;
}

int find_tracked(uint64_t line) {
  const unsigned base = static_cast<unsigned>(mix64(line) % TRACK_BUCKETS) * 2;
  for (unsigned w = 0; w < 2; ++w) {
    TrackedLine &e = tracked[base + w];
    if (e.valid && e.line == line) {
      if (e.state == 1 && static_cast<uint32_t>(operation_count - e.age) > 1024) {
        e.valid = 0;
        return -1;
      }
      return static_cast<int>(base + w);
    }
  }
  return -1;
}

bool is_tracked(uint64_t line) {
  return find_tracked(line) >= 0;
}

TrackedLine &replacement_entry(uint64_t line) {
  const unsigned base = static_cast<unsigned>(mix64(line) % TRACK_BUCKETS) * 2;
  if (!tracked[base].valid)
    return tracked[base];
  if (!tracked[base + 1].valid)
    return tracked[base + 1];
  return static_cast<uint32_t>(operation_count - tracked[base].age) >=
                 static_cast<uint32_t>(operation_count - tracked[base + 1].age)
             ? tracked[base]
             : tracked[base + 1];
}

void try_prefetch(uint64_t line, uint16_t owner) {
  if (is_tracked(line))
    return;
  if (prefetch_line(line << 6, 1) == 0)
    return;
  TrackedLine &e = replacement_entry(line);
  e.line = line;
  e.age = operation_count;
  e.owner = owner;
  e.state = 1;
  e.valid = 1;
}

void predict_correlated(uint64_t ip, const IpHistory &history,
                        uint64_t line, uint16_t owner) {
  int16_t first_delta = 0;
  uint8_t first_confidence = 0;
  const uint64_t first_key = context_key(ip, history.d2, history.d1);
  if (!predict(first_key, first_delta, first_confidence) || first_confidence < 2)
    return;

  uint64_t first_line = 0;
  if (!add_delta(line, first_delta, first_line) ||
      (first_line >> 6) != (line >> 6))
    return;
  try_prefetch(first_line, owner);

  if (first_confidence < 3 || history.score < 5)
    return;
  int16_t second_delta = 0;
  uint8_t second_confidence = 0;
  const uint64_t second_key = context_key(ip, history.d1, first_delta);
  if (!predict(second_key, second_delta, second_confidence) ||
      second_confidence < 3)
    return;
  uint64_t second_line = 0;
  if (add_delta(first_line, second_delta, second_line) &&
      (second_line >> 6) == (line >> 6))
    try_prefetch(second_line, owner);
}
} // namespace

void pf_init() {
  memset(histories, 0, sizeof(histories));
  memset(correlations, 0, sizeof(correlations));
  memset(tracked, 0, sizeof(tracked));
  operation_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operation_count;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    const int slot = find_tracked(line);
    if (slot >= 0) {
      TrackedLine &e = tracked[slot];
      if (e.state == 2)
        adjust_score(e.owner, true);
      e.state = 3;
      e.owner = NO_OWNER;
      e.age = operation_count;
    }
  }

  const unsigned owner = static_cast<unsigned>(ip % IP_ENTRIES);
  IpHistory &h = histories[owner];
  if (!h.valid || h.tag != ip) {
    h.tag = ip;
    h.last_line = line;
    h.d1 = 0;
    h.d2 = 0;
    h.count = 0;
    h.stride_confidence = 0;
    h.score = 3;
    h.valid = 1;
    return;
  }

  int32_t difference = 0;
  if (line >= h.last_line) {
    const uint64_t diff = line - h.last_line;
    h.last_line = line;
    if (diff == 0)
      return;
    if (diff > MAX_DELTA)
      goto reset_history;
    difference = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = h.last_line - line;
    h.last_line = line;
    if (diff > MAX_DELTA)
      goto reset_history;
    difference = -static_cast<int32_t>(diff);
  }

  if (h.count >= 2)
    train(context_key(ip, h.d2, h.d1), static_cast<int16_t>(difference));

  if (h.count == 0) {
    h.stride_confidence = 1;
  } else if (difference == h.d1) {
    if (h.stride_confidence < 3)
      ++h.stride_confidence;
  } else {
    h.stride_confidence = 1;
  }
  h.d2 = h.d1;
  h.d1 = static_cast<int16_t>(difference);
  if (h.count < 2)
    ++h.count;
  if (h.count < 2)
    return;

  if (h.stride_confidence >= 2) {
    const int degree = h.score >= 6 ? 3 : (h.score >= 3 ? 2 : 1);
    for (int d = 1; d <= degree; ++d) {
      uint64_t candidate = 0;
      if (!add_delta(line, difference * d, candidate) ||
          (candidate >> 6) != (line >> 6))
        break;
      try_prefetch(candidate, static_cast<uint16_t>(owner));
    }
  } else {
    predict_correlated(ip, h, line, static_cast<uint16_t>(owner));
  }
  return;

reset_history:
  h.d1 = 0;
  h.d2 = 0;
  h.count = 0;
  h.stride_confidence = 0;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int old_slot = find_tracked(old_line);
    if (old_slot >= 0) {
      TrackedLine &old = tracked[old_slot];
      if (old.state == 2)
        adjust_score(old.owner, false);
      old.valid = 0;
    }
  }

  const uint64_t line = addr >> 6;
  const int slot = find_tracked(line);
  TrackedLine *e = slot >= 0 ? &tracked[slot] : &replacement_entry(line);
  e->line = line;
  e->age = operation_count;
  e->valid = 1;
  if (prefetch) {
    e->state = 2;
    // Preserve the issuing PC recorded when the request was accepted.
    if (slot < 0)
      e->owner = NO_OWNER;
  } else {
    e->state = 3;
    e->owner = NO_OWNER;
  }
}