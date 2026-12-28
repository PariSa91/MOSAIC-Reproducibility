#include "pf_api.h"

namespace {
constexpr int STREAM_SIZE = 256;
constexpr int CORR_SIZE = 256;
constexpr int TRACK_SIZE = 512;
constexpr int MAX_DELTA = 4096;

struct StreamEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t older_delta;
  int32_t newer_delta;
  uint8_t valid;
  uint8_t stride_confidence;
  uint8_t useful;
  uint8_t wasted;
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
  uint8_t valid;
};

StreamEntry streams[STREAM_SIZE];
CorrelationEntry correlations[CORR_SIZE];
TrackEntry tracked[TRACK_SIZE];

static_assert(sizeof(streams) + sizeof(correlations) + sizeof(tracked) <= 32768,
              "prefetcher metadata exceeds 32 KiB");

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= UINT64_C(0xbf58476d1ce4e5b9);
  x ^= x >> 27;
  x *= UINT64_C(0x94d049bb133111eb);
  x ^= x >> 31;
  return x;
}

int stream_index(uint64_t ip) {
  return static_cast<int>(mix64(ip) % STREAM_SIZE);
}

int correlation_index(uint64_t ip, int32_t older, int32_t newer) {
  uint64_t key = ip ^ (static_cast<uint64_t>(static_cast<uint32_t>(older)) << 1) ^
                 (static_cast<uint64_t>(static_cast<uint32_t>(newer)) << 33);
  return static_cast<int>(mix64(key) % CORR_SIZE);
}

bool same_context(const CorrelationEntry &e, uint64_t ip,
                  int32_t older, int32_t newer) {
  return e.valid && e.ip == ip && e.older_delta == older && e.newer_delta == newer;
}

void train_correlation(uint64_t ip, int32_t older, int32_t newer, int32_t next) {
  const int index = correlation_index(ip, older, newer);
  CorrelationEntry &e = correlations[index];
  if (!same_context(e, ip, older, newer)) {
    e.ip = ip;
    e.older_delta = older;
    e.newer_delta = newer;
    e.next_delta = next;
    e.confidence = 1;
    e.valid = 1;
  } else if (e.next_delta == next) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.next_delta = next;
    e.confidence = 1;
  }
}

bool correlation_prediction(uint64_t ip, int32_t older, int32_t newer,
                            int32_t &next, uint8_t &confidence) {
  const CorrelationEntry &e = correlations[correlation_index(ip, older, newer)];
  if (!same_context(e, ip, older, newer) || e.confidence < 2) return false;
  next = e.next_delta;
  confidence = e.confidence;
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

bool get_prediction(uint64_t ip, int32_t older, int32_t newer,
                    bool stable_stride, int32_t stride,
                    int32_t &next, uint8_t &confidence) {
  if (correlation_prediction(ip, older, newer, next, confidence) &&
      next != 0 && next >= -MAX_DELTA && next <= MAX_DELTA)
    return true;
  if (stable_stride && stride != 0) {
    next = stride;
    confidence = 1;
    return true;
  }
  return false;
}

void resolve_track(uint64_t line, bool useful) {
  TrackEntry &t = tracked[line % TRACK_SIZE];
  if (!t.valid || t.line != line) return;

  const int index = stream_index(t.owner_ip);
  StreamEntry &s = streams[index];
  if (s.valid && s.ip == t.owner_ip) {
    if (static_cast<unsigned>(s.useful) + s.wasted >= 24) {
      s.useful = static_cast<uint8_t>(s.useful / 2);
      s.wasted = static_cast<uint8_t>(s.wasted / 2);
    }
    if (useful) {
      if (s.useful < 255) ++s.useful;
    } else {
      if (s.wasted < 255) ++s.wasted;
    }
  }
  t.valid = 0;
}

bool is_tracked(uint64_t line) {
  const TrackEntry &t = tracked[line % TRACK_SIZE];
  return t.valid && t.line == line;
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
  resolve_track(line, useful_prefetch != 0);

  const int index = stream_index(ip);
  StreamEntry &s = streams[index];
  if (!s.valid || s.ip != ip) {
    s.ip = ip;
    s.last_line = line;
    s.older_delta = 0;
    s.newer_delta = 0;
    s.stride_confidence = 0;
    s.useful = 0;
    s.wasted = 0;
    s.valid = 1;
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
    s.stride_confidence = 0;
    return;
  }

  if (s.older_delta != 0 && s.newer_delta != 0)
    train_correlation(ip, s.older_delta, s.newer_delta, observed);

  const int32_t prior_delta = s.newer_delta;
  if (prior_delta == observed) {
    if (s.stride_confidence < 7) ++s.stride_confidence;
  } else {
    s.stride_confidence = 0;
  }
  s.older_delta = s.newer_delta;
  s.newer_delta = observed;

  const bool stable_stride = s.stride_confidence >= 2;
  int32_t first_next = 0;
  uint8_t first_confidence = 0;
  if (s.older_delta == 0 ||
      !get_prediction(ip, s.older_delta, s.newer_delta, stable_stride,
                      s.newer_delta, first_next, first_confidence))
    return;

  int l1_depth = 1;
  if (stable_stride || first_confidence >= 3) l1_depth = 2;
  const bool allow_far_l2 = l1_depth == 2 && s.useful >= 3 && s.useful > s.wasted;
  const int max_depth = allow_far_l2 ? 3 : l1_depth;

  uint64_t predicted_line = line;
  int32_t older = s.older_delta;
  int32_t newer = s.newer_delta;
  int32_t next = first_next;
  uint8_t confidence = first_confidence;
  uint64_t issued[3] = {0, 0, 0};
  int issued_count = 0;

  for (int distance = 1; distance <= max_depth; ++distance) {
    uint64_t target = 0;
    if (!add_delta(predicted_line, next, target)) break;

    bool duplicate = (target == line) || is_tracked(target);
    for (int i = 0; i < issued_count; ++i)
      if (issued[i] == target) duplicate = true;

    if (!duplicate) {
      const int fill_l1 = (distance <= l1_depth) ? 1 : 0;
      if (prefetch_line(target << 6, fill_l1) == 0) break;
      issued[issued_count++] = target;
      if (fill_l1) {
        TrackEntry &t = tracked[target % TRACK_SIZE];
        t.line = target;
        t.owner_ip = ip;
        t.valid = 1;
      }
    }

    predicted_line = target;
    older = newer;
    newer = next;
    if (distance == max_depth) break;
    if (!get_prediction(ip, older, newer, stable_stride, s.newer_delta,
                        next, confidence))
      break;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve_track(evicted_addr >> 6, false);
}