#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 511;
constexpr unsigned CORR_ENTRIES = 511;
constexpr unsigned TRACK_ENTRIES = 512;
constexpr int MAX_DELTA = 32767;

struct IpHistory {
  uint64_t tag;
  uint64_t last_line;
  int32_t d1;
  int32_t d2;
  uint8_t valid;
  uint8_t count;
  uint8_t stride_confidence;
  uint8_t utility;
  uint8_t padding[4];
};

struct CorrEntry {
  uint64_t key;
  int32_t next_delta;
  uint8_t confidence;
  uint8_t valid;
  uint8_t padding[2];
};

// state: 1 = accepted request pending, 2 = resident and unused, 3 = used.
struct TrackedLine {
  uint64_t line;
  uint32_t age;
  uint16_t owner_sig;
  uint8_t owner_idx;
  uint8_t state;
};

static_assert(sizeof(IpHistory) == 32, "unexpected history entry size");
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

uint16_t pc_signature(uint64_t ip) {
  const uint64_t h = mix64(ip);
  return static_cast<uint16_t>(h ^ (h >> 16) ^ (h >> 32) ^ (h >> 48));
}

uint64_t context_key(uint64_t ip, int32_t older, int32_t newer) {
  const uint64_t deltas =
      (static_cast<uint64_t>(static_cast<uint32_t>(older)) << 32) |
      static_cast<uint32_t>(newer);
  return mix64(ip ^ mix64(deltas + 0x9e3779b97f4a7c15ULL));
}

void train(uint64_t key, int32_t delta) {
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

bool predict(uint64_t key, int32_t &delta, uint8_t &confidence) {
  const CorrEntry &entry = correlations[key % CORR_ENTRIES];
  if (!entry.valid || entry.key != key)
    return false;
  delta = entry.next_delta;
  confidence = entry.confidence;
  return true;
}

bool add_offset(uint64_t base, int64_t offset, uint64_t &result) {
  // Physical line numbers derived from byte addresses fit safely in int64_t.
  const int64_t candidate = static_cast<int64_t>(base) + offset;
  if (candidate < 0)
    return false;
  result = static_cast<uint64_t>(candidate);
  return result != base;
}

bool add_delta(uint64_t base, int32_t delta, uint64_t &result) {
  if (delta == 0 || delta > MAX_DELTA || delta < -MAX_DELTA)
    return false;
  return add_offset(base, delta, result);
}

void adjust_owner(uint8_t owner_idx, uint16_t owner_sig, int change) {
  if (owner_idx >= IP_ENTRIES)
    return;
  IpHistory &history = histories[owner_idx];
  if (!history.valid || pc_signature(history.tag) != owner_sig)
    return;
  const int value = static_cast<int>(history.utility) + change;
  history.utility = static_cast<uint8_t>(std::max(0, std::min(15, value)));
}

bool already_tracked(uint64_t line) {
  TrackedLine &entry = tracked[mix64(line) % TRACK_ENTRIES];
  if (!entry.state || entry.line != line)
    return false;
  if (entry.state == 1 &&
      static_cast<uint32_t>(operation_count - entry.age) > 512) {
    entry.state = 0;
    return false;
  }
  return true;
}

void try_prefetch(uint64_t line, unsigned owner_idx, uint16_t owner_sig) {
  if (already_tracked(line))
    return;
  if (prefetch_line(line << 6, 1) != 0) {
    TrackedLine &entry = tracked[mix64(line) % TRACK_ENTRIES];
    entry.line = line;
    entry.age = operation_count;
    entry.owner_idx = static_cast<uint8_t>(owner_idx);
    entry.owner_sig = owner_sig;
    entry.state = 1;
  }
}

void predict_correlated(uint64_t ip, const IpHistory &history, uint64_t line,
                        unsigned owner_idx, uint16_t owner_sig) {
  int32_t first_delta = 0;
  uint8_t first_confidence = 0;
  const uint64_t first_key = context_key(ip, history.d2, history.d1);
  if (!predict(first_key, first_delta, first_confidence) ||
      first_confidence < 2)
    return;

  uint64_t first_line = 0;
  if (!add_delta(line, first_delta, first_line) ||
      (first_line >> 6) != (line >> 6))
    return;
  try_prefetch(first_line, owner_idx, owner_sig);

  if (first_confidence < 3 || history.utility < 10)
    return;
  int32_t second_delta = 0;
  uint8_t second_confidence = 0;
  const uint64_t second_key = context_key(ip, history.d1, first_delta);
  if (!predict(second_key, second_delta, second_confidence) ||
      second_confidence < 3)
    return;

  uint64_t second_line = 0;
  if (add_delta(first_line, second_delta, second_line) &&
      (second_line >> 6) == (line >> 6))
    try_prefetch(second_line, owner_idx, owner_sig);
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
  TrackedLine &accessed = tracked[mix64(line) % TRACK_ENTRIES];
  if (accessed.state && accessed.line == line) {
    if (useful_prefetch && accessed.state == 2) {
      adjust_owner(accessed.owner_idx, accessed.owner_sig, 2);
      accessed.state = 3;
    } else if (accessed.state == 1) {
      // A demand reached the line before its accepted prefetch was recorded as filled.
      accessed.state = 0;
    }
  }

  const unsigned owner_idx = static_cast<unsigned>(ip % IP_ENTRIES);
  IpHistory &history = histories[owner_idx];
  if (!history.valid || history.tag != ip) {
    history.tag = ip;
    history.last_line = line;
    history.d1 = 0;
    history.d2 = 0;
    history.count = 0;
    history.stride_confidence = 0;
    history.utility = 8;
    history.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(history.last_line);
  history.last_line = line;
  if (difference == 0)
    return;
  if (difference > MAX_DELTA || difference < -MAX_DELTA) {
    history.d1 = 0;
    history.d2 = 0;
    history.count = 0;
    history.stride_confidence = 0;
    return;
  }

  const int32_t delta = static_cast<int32_t>(difference);
  if (history.count >= 2)
    train(context_key(ip, history.d2, history.d1), delta);

  if (history.count == 0) {
    history.stride_confidence = 1;
  } else if (delta == history.d1) {
    if (history.stride_confidence < 3)
      ++history.stride_confidence;
  } else {
    history.stride_confidence = 1;
  }

  history.d2 = history.d1;
  history.d1 = delta;
  if (history.count < 2)
    ++history.count;
  if (history.count < 2 || history.utility < 3)
    return;

  const uint16_t owner_sig = pc_signature(ip);
  if (history.stride_confidence >= 2) {
    const int degree = history.utility >= 11 ? 3 :
                       history.utility >= 6 ? 2 : 1;
    for (int d = 1; d <= degree; ++d) {
      uint64_t candidate = 0;
      if (!add_offset(line, static_cast<int64_t>(delta) * d, candidate) ||
          (candidate >> 6) != (line >> 6))
        break;
      try_prefetch(candidate, owner_idx, owner_sig);
    }
  } else {
    predict_correlated(ip, history, line, owner_idx, owner_sig);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  ++operation_count;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackedLine &old_entry = tracked[mix64(evicted_line) % TRACK_ENTRIES];
    if (old_entry.state && old_entry.line == evicted_line) {
      if (old_entry.state == 2)
        adjust_owner(old_entry.owner_idx, old_entry.owner_sig, -1);
      old_entry.state = 0;
    }
  }

  const uint64_t line = addr >> 6;
  TrackedLine &entry = tracked[mix64(line) % TRACK_ENTRIES];
  if (!entry.state || entry.line != line)
    return;
  if (prefetch && entry.state == 1) {
    entry.state = 2;
    entry.age = operation_count;
  } else if (!prefetch && entry.state == 1) {
    // The demand fill satisfied or superseded the outstanding request.
    entry.state = 0;
  }
}