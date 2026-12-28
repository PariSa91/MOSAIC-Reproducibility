#include "pf_api.h"

namespace {
constexpr int STREAM_SIZE = 384;
constexpr int CORR_SIZE = 256;
constexpr int TRACK_SIZE = 256;
constexpr int MAX_DELTA = 4096;

struct StreamEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t older_delta;
  int32_t newer_delta;
  int32_t stride;
  uint8_t stride_conf;
  uint8_t useful;
  uint8_t wasted;
  uint8_t valid;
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

int stream_index(uint64_t ip) {
  return static_cast<int>(mix64(ip) % STREAM_SIZE);
}

int correlation_index(uint64_t ip, int32_t older, int32_t newer) {
  const uint64_t h = mix64(ip ^
      (static_cast<uint64_t>(static_cast<uint32_t>(older)) << 1) ^
      (static_cast<uint64_t>(static_cast<uint32_t>(newer)) << 33));
  return static_cast<int>(h % CORR_SIZE);
}

bool same_context(const CorrelationEntry &e, uint64_t ip,
                  int32_t older, int32_t newer) {
  return e.valid && e.ip == ip && e.older_delta == older &&
         e.newer_delta == newer;
}

void train_correlation(uint64_t ip, int32_t older, int32_t newer,
                       int32_t next) {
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

bool predict_delta(uint64_t ip, int32_t older, int32_t newer,
                   int32_t &next) {
  const CorrelationEntry &e = correlations[correlation_index(ip, older, newer)];
  if (!same_context(e, ip, older, newer) || e.confidence < 3) return false;
  next = e.next_delta;
  return next != 0 && next <= MAX_DELTA && next >= -MAX_DELTA;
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

  const uint16_t index = t.owner_index;
  if (index < STREAM_SIZE) {
    StreamEntry &s = streams[index];
    if (s.valid && s.tag == t.owner_ip) {
      if (s.useful >= 200 || s.wasted >= 200) {
        s.useful = static_cast<uint8_t>(s.useful / 2);
        s.wasted = static_cast<uint8_t>(s.wasted / 2);
      }
      if (useful) {
        if (s.useful != 255) ++s.useful;
      } else {
        if (s.wasted != 255) ++s.wasted;
      }
    }
  }
  t.valid = 0;
}

bool in_same_page(uint64_t line, uint64_t current_line) {
  return (line >> 6) == (current_line >> 6);
}

void issue_target(uint64_t target, uint64_t current_line, int fill_l1,
                  uint16_t owner_index, uint64_t owner_ip) {
  if (!in_same_page(target, current_line)) return;
  if (is_tracked(target)) return;

  if (prefetch_line(target << 6, fill_l1) != 0 && fill_l1) {
    TrackEntry &t = tracked[target % TRACK_SIZE];
    t.line = target;
    t.owner_ip = owner_ip;
    t.owner_index = owner_index;
    t.valid = 1;
  }
}
}

void pf_init() {
  memset(streams, 0, sizeof(streams));
  memset(correlations, 0, sizeof(correlations));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  if (useful_prefetch) resolve_tracked(line, true);

  const int index = stream_index(ip);
  StreamEntry &s = streams[index];
  if (!s.valid || s.tag != ip) {
    s.tag = ip;
    s.last_line = line;
    s.older_delta = 0;
    s.newer_delta = 0;
    s.stride = 0;
    s.stride_conf = 0;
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
    s.stride = 0;
    s.stride_conf = 0;
    return;
  }

  if (s.older_delta != 0 && s.newer_delta != 0)
    train_correlation(ip, s.older_delta, s.newer_delta, observed);

  if (observed == s.newer_delta) {
    s.stride = observed;
    if (s.stride_conf < 7) ++s.stride_conf;
  } else {
    s.stride = observed;
    s.stride_conf = 0;
  }

  s.older_delta = s.newer_delta;
  s.newer_delta = observed;

  const bool feedback_good = s.useful >= 2 && s.useful > s.wasted;
  const bool feedback_bad = s.wasted >= 4 && s.wasted > 2 * s.useful;
  const int max_l1_depth = feedback_good && !feedback_bad ? 2 : 1;
  const bool allow_l2_far = s.useful >= 4 && s.useful > s.wasted + 1;

  if (s.stride_conf >= 1 && s.stride != 0) {
    for (int distance = 1; distance <= max_l1_depth; ++distance) {
      uint64_t target = 0;
      if (!add_delta(line, s.stride * distance, target)) break;
      issue_target(target, line, 1, static_cast<uint16_t>(index), ip);
    }
    if (allow_l2_far) {
      uint64_t target = 0;
      if (add_delta(line, s.stride * 3, target))
        issue_target(target, line, 0, static_cast<uint16_t>(index), ip);
    }
    return;
  }

  int32_t older = s.older_delta;
  int32_t newer = s.newer_delta;
  uint64_t predicted_line = line;
  const int max_depth = allow_l2_far ? 3 : max_l1_depth;
  for (int distance = 1; distance <= max_depth; ++distance) {
    int32_t next = 0;
    if (!predict_delta(ip, older, newer, next)) break;
    uint64_t target = 0;
    if (!add_delta(predicted_line, next, target)) break;

    if (distance <= max_l1_depth) {
      issue_target(target, line, 1, static_cast<uint16_t>(index), ip);
    } else {
      issue_target(target, line, 0, static_cast<uint16_t>(index), ip);
    }

    predicted_line = target;
    older = newer;
    newer = next;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve_tracked(evicted_addr >> 6, false);
}