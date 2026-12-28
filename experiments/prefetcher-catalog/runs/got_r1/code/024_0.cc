#include "pf_api.h"

namespace {
constexpr std::size_t PC_ENTRIES = 256;
constexpr std::size_t PRED_ENTRIES = 256;
constexpr std::size_t TRACK_SETS = 128;
constexpr std::size_t TRACK_WAYS = 2;
constexpr unsigned MAX_LOOKAHEAD = 2;
constexpr uint64_t TRACK_LIFETIME = 512;

struct PcHistory {
  uint64_t tag;
  uint64_t last_line;
  int64_t older_delta;
  int64_t recent_delta;
  uint8_t delta_count;
  bool valid;
};

struct PredictorEntry {
  uint64_t signature;
  int64_t next_delta;
  uint8_t confidence;
  uint8_t utility;
  bool valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_signature;
  uint64_t last_touch;
  uint16_t owner_index;
  bool valid;
  bool prefetched;
};

PcHistory histories[PC_ENTRIES];
PredictorEntry predictors[PRED_ENTRIES];
TrackEntry tracked[TRACK_SETS * TRACK_WAYS];
uint8_t track_hand[TRACK_SETS];
uint64_t access_count;

static_assert(sizeof(histories) + sizeof(predictors) + sizeof(tracked) +
              sizeof(track_hand) <= 32768,
              "prefetch metadata exceeds 32 KiB");

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

inline uint64_t context_signature(uint64_t ip, int64_t older,
                                  int64_t recent) {
  uint64_t h = mix64(ip ^ 0x9e3779b97f4a7c15ULL);
  h = mix64(h ^ mix64(static_cast<uint64_t>(older) +
                      0x243f6a8885a308d3ULL));
  return mix64(h ^ mix64(static_cast<uint64_t>(recent) +
                         0x13198a2e03707344ULL));
}

inline std::size_t track_set(uint64_t line) {
  return static_cast<std::size_t>(mix64(line)) & (TRACK_SETS - 1);
}

inline void adjust_utility(uint16_t index, uint64_t signature, bool useful) {
  if (index >= PRED_ENTRIES)
    return;
  PredictorEntry& p = predictors[index];
  if (!p.valid || p.signature != signature)
    return;
  const int value = static_cast<int>(p.utility) + (useful ? 1 : -1);
  p.utility = static_cast<uint8_t>(std::max(0, std::min(7, value)));
}

inline TrackEntry* find_track(uint64_t line) {
  const std::size_t base = track_set(line) * TRACK_WAYS;
  for (std::size_t i = 0; i < TRACK_WAYS; ++i) {
    TrackEntry& t = tracked[base + i];
    if (!t.valid)
      continue;
    if (access_count - t.last_touch > TRACK_LIFETIME) {
      t.valid = false;
      continue;
    }
    if (t.line == line) {
      t.last_touch = access_count;
      return &t;
    }
  }
  return nullptr;
}

inline void remember_request(uint64_t line, std::size_t owner_index,
                             uint64_t signature) {
  const std::size_t set = track_set(line);
  const std::size_t base = set * TRACK_WAYS;
  std::size_t selected = base + track_hand[set];
  uint64_t oldest = UINT64_MAX;

  for (std::size_t i = 0; i < TRACK_WAYS; ++i) {
    TrackEntry& t = tracked[base + i];
    if (!t.valid || access_count - t.last_touch > TRACK_LIFETIME) {
      selected = base + i;
      oldest = 0;
      break;
    }
    if (t.last_touch < oldest) {
      oldest = t.last_touch;
      selected = base + i;
    }
  }

  track_hand[set] = static_cast<uint8_t>((selected - base + 1) % TRACK_WAYS);
  TrackEntry& t = tracked[selected];
  t.line = line;
  t.owner_signature = signature;
  t.last_touch = access_count;
  t.owner_index = static_cast<uint16_t>(owner_index);
  t.valid = true;
  t.prefetched = false;
}

inline bool add_delta(uint64_t line, int64_t delta, uint64_t& result) {
  const int64_t base = static_cast<int64_t>(line);
  if ((delta > 0 && base > INT64_MAX - delta) ||
      (delta < 0 && base < INT64_MIN - delta))
    return false;
  const int64_t sum = base + delta;
  if (sum < 0)
    return false;
  result = static_cast<uint64_t>(sum);
  return true;
}

inline void train_context(uint64_t signature, int64_t observed_delta) {
  const std::size_t index = static_cast<std::size_t>(signature) &
                            (PRED_ENTRIES - 1);
  PredictorEntry& p = predictors[index];
  if (!p.valid || p.signature != signature) {
    p.signature = signature;
    p.next_delta = observed_delta;
    p.confidence = 1;
    p.utility = 3;
    p.valid = true;
    return;
  }

  if (p.next_delta == observed_delta) {
    if (p.confidence < 7)
      ++p.confidence;
  } else {
    p.next_delta = observed_delta;
    p.confidence = 1;
  }
}

inline void issue_correlated(uint64_t ip, uint64_t current_line,
                             int64_t older, int64_t recent) {
  uint64_t simulated_line = current_line;
  int64_t simulated_older = older;
  int64_t simulated_recent = recent;
  uint64_t previous_target = UINT64_MAX;

  for (unsigned depth = 0; depth < MAX_LOOKAHEAD; ++depth) {
    const uint64_t signature = context_signature(
        ip, simulated_older, simulated_recent);
    const std::size_t index = static_cast<std::size_t>(signature) &
                              (PRED_ENTRIES - 1);
    PredictorEntry& p = predictors[index];
    if (!p.valid || p.signature != signature || p.confidence < 2 ||
        p.utility < 2 || p.next_delta == 0)
      break;

    uint64_t target;
    if (!add_delta(simulated_line, p.next_delta, target))
      break;

    if (target != previous_target && find_track(target) == nullptr) {
      const int accepted = prefetch_line(target << 6, depth == 0 ? 1 : 0);
      if (accepted == 0)
        break;
      remember_request(target, index, signature);
      previous_target = target;
    }

    simulated_line = target;
    simulated_older = simulated_recent;
    simulated_recent = p.next_delta;
  }
}
} // namespace

void pf_init() {
  memset(histories, 0, sizeof(histories));
  memset(predictors, 0, sizeof(predictors));
  memset(tracked, 0, sizeof(tracked));
  memset(track_hand, 0, sizeof(track_hand));
  access_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++access_count;

  const uint64_t line = addr >> 6;
  TrackEntry* requested = find_track(line);
  if (requested) {
    if (useful_prefetch && requested->prefetched)
      adjust_utility(requested->owner_index, requested->owner_signature, true);
    requested->valid = false;
  }

  const std::size_t index = static_cast<std::size_t>(ip) & (PC_ENTRIES - 1);
  PcHistory& h = histories[index];
  if (!h.valid || h.tag != ip) {
    h.tag = ip;
    h.last_line = line;
    h.older_delta = 0;
    h.recent_delta = 0;
    h.delta_count = 0;
    h.valid = true;
    return;
  }

  const int64_t delta = static_cast<int64_t>(line) -
                        static_cast<int64_t>(h.last_line);
  h.last_line = line;
  if (delta == 0)
    return;

  if (h.delta_count >= 2) {
    const uint64_t signature = context_signature(
        ip, h.older_delta, h.recent_delta);
    train_context(signature, delta);
  }

  h.older_delta = h.recent_delta;
  h.recent_delta = delta;
  if (h.delta_count < 2)
    ++h.delta_count;

  if (h.delta_count >= 2)
    issue_correlated(ip, line, h.older_delta, h.recent_delta);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    TrackEntry* old = find_track(evicted_addr >> 6);
    if (old) {
      if (old->prefetched)
        adjust_utility(old->owner_index, old->owner_signature, false);
      old->valid = false;
    }
  }

  TrackEntry* filled = find_track(addr >> 6);
  if (filled) {
    if (prefetch)
      filled->prefetched = true;
    else
      filled->valid = false;
  }
}