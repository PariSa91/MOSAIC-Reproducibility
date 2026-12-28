#include "pf_api.h"

namespace {
constexpr int STREAM_SIZE = 512;
constexpr int CORR_SIZE = 512;
constexpr int TRACK_SIZE = 128;
constexpr int MAX_DELTA = 4096;
constexpr uint8_t STREAM_VALID = 1u;

struct StreamEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t older_delta;
  int32_t newer_delta;
  uint8_t valid;
  uint8_t useful_far;
  uint8_t evicted_far;
};

struct CorrelationEntry {
  uint64_t ip;
  int32_t older_delta;
  int32_t newer_delta;
  int32_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint16_t owner_index;
  uint8_t distance;
  uint8_t valid;
};

static_assert(STREAM_SIZE * sizeof(StreamEntry) +
              CORR_SIZE * sizeof(CorrelationEntry) +
              TRACK_SIZE * sizeof(TrackEntry) <= 32768,
              "prefetcher metadata exceeds budget");

StreamEntry streams[STREAM_SIZE];
CorrelationEntry correlations[CORR_SIZE];
TrackEntry tracked[TRACK_SIZE];

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= UINT64_C(0xbf58476d1ce4e5b9);
  x ^= x >> 27;
  x *= UINT64_C(0x94d049bb133111eb);
  x ^= x >> 31;
  return x;
}

int correlation_index(uint64_t ip, int32_t older, int32_t newer) {
  uint64_t h = mix64(ip ^ (static_cast<uint64_t>(static_cast<uint32_t>(older)) << 1) ^
                     (static_cast<uint64_t>(static_cast<uint32_t>(newer)) << 33));
  return static_cast<int>(h % CORR_SIZE);
}

bool same_context(const CorrelationEntry &e, uint64_t ip,
                  int32_t older, int32_t newer) {
  return e.valid && e.ip == ip && e.older_delta == older && e.newer_delta == newer;
}

void train_correlation(uint64_t ip, int32_t older, int32_t newer, int32_t next) {
  const int index = correlation_index(ip, older, newer);
  CorrelationEntry &e = correlations[index];
  if (!same_context(e, ip, older, newer) || e.next_delta != next) {
    e.ip = ip;
    e.older_delta = older;
    e.newer_delta = newer;
    e.next_delta = next;
    e.confidence = 1;
    e.valid = 1;
  } else if (e.confidence < 7) {
    ++e.confidence;
  }
}

bool predict_delta(uint64_t ip, int32_t older, int32_t newer, int32_t &next) {
  const CorrelationEntry &e = correlations[correlation_index(ip, older, newer)];
  if (!same_context(e, ip, older, newer) || e.confidence < 2) return false;
  next = e.next_delta;
  return true;
}

bool add_delta(uint64_t line, int32_t delta, uint64_t &result) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint32_t>(delta);
    if (line > (UINT64_MAX >> 6) - amount) return false;
    result = line + amount;
  } else if (delta < 0) {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (line < amount) return false;
    result = line - amount;
  } else {
    return false;
  }
  return true;
}

bool is_tracked(uint64_t line) {
  const TrackEntry &t = tracked[line % TRACK_SIZE];
  return t.valid && t.line == line;
}

void resolve_tracked(uint64_t line, bool useful) {
  TrackEntry &t = tracked[line % TRACK_SIZE];
  if (!t.valid || t.line != line) return;

  if (t.distance == 2 && t.owner_index < STREAM_SIZE) {
    StreamEntry &owner = streams[t.owner_index];
    if ((owner.valid & STREAM_VALID) && owner.tag == t.owner_ip) {
      if (owner.useful_far >= 200 || owner.evicted_far >= 200) {
        owner.useful_far = static_cast<uint8_t>(owner.useful_far / 2);
        owner.evicted_far = static_cast<uint8_t>(owner.evicted_far / 2);
      }
      if (useful) {
        if (owner.useful_far != 255) ++owner.useful_far;
      } else {
        if (owner.evicted_far != 255) ++owner.evicted_far;
      }
    }
  }
  t.valid = 0;
}
}

void pf_init() {
  memset(streams, 0, sizeof(streams));
  memset(correlations, 0, sizeof(correlations));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  if (useful_prefetch) resolve_tracked(line, true);

  const int index = static_cast<int>(mix64(ip) % STREAM_SIZE);
  StreamEntry &s = streams[index];
  if (!(s.valid & STREAM_VALID) || s.tag != ip) {
    s.tag = ip;
    s.last_line = line;
    s.older_delta = 0;
    s.newer_delta = 0;
    s.useful_far = 0;
    s.evicted_far = 0;
    s.valid = STREAM_VALID;
    return;
  }

  if (line == s.last_line) return;

  int32_t observed = 0;
  if (line > s.last_line) {
    const uint64_t diff = line - s.last_line;
    if (diff <= MAX_DELTA) observed = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = s.last_line - line;
    if (diff <= MAX_DELTA) observed = -static_cast<int32_t>(diff);
  }
  s.last_line = line;

  if (observed == 0) {
    s.older_delta = 0;
    s.newer_delta = 0;
    return;
  }

  if (s.older_delta != 0 && s.newer_delta != 0)
    train_correlation(ip, s.older_delta, s.newer_delta, observed);

  s.older_delta = s.newer_delta;
  s.newer_delta = observed;
  if (s.older_delta == 0) return;

  int32_t older = s.older_delta;
  int32_t newer = s.newer_delta;
  uint64_t predicted_line = line;

  const bool allow_farther = s.useful_far >= 2 && s.useful_far > s.evicted_far;
  const int max_depth = allow_farther ? 3 : 2;
  for (int distance = 1; distance <= max_depth; ++distance) {
    int32_t next = 0;
    if (!predict_delta(ip, older, newer, next)) break;
    if (next == 0 || next > MAX_DELTA || next < -MAX_DELTA) break;

    uint64_t target = 0;
    if (!add_delta(predicted_line, next, target)) break;
    if (distance <= 2 && is_tracked(target)) {
      predicted_line = target;
      older = newer;
      newer = next;
      continue;
    }

    const int fill_l1 = (distance <= 2) ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) == 0) break;

    if (distance == 2) {
      TrackEntry &t = tracked[target % TRACK_SIZE];
      t.line = target;
      t.owner_ip = ip;
      t.owner_index = static_cast<uint16_t>(index);
      t.distance = 2;
      t.valid = 1;
    }

    predicted_line = target;
    older = newer;
    newer = next;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve_tracked(evicted_addr >> 6, false);
}