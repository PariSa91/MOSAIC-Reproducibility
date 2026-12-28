#include "pf_api.h"

namespace {
constexpr int STREAM_SIZE = 128;
constexpr int CORR_SIZE = 512;
constexpr int TRACK_SIZE = 512;
constexpr int MAX_DELTA = 4096;

struct StreamEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t older_delta;
  int32_t newer_delta;
  int32_t stride;
  uint8_t valid;
  uint8_t stride_conf;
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
  uint16_t owner_index;
  uint8_t distance;
  uint8_t valid;
};

static_assert(sizeof(StreamEntry) * STREAM_SIZE +
              sizeof(CorrelationEntry) * CORR_SIZE +
              sizeof(TrackEntry) * TRACK_SIZE <= 32768,
              "prefetcher metadata exceeds 32 KiB");

StreamEntry streams[STREAM_SIZE];
CorrelationEntry correlations[CORR_SIZE];
TrackEntry tracked[TRACK_SIZE];

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= UINT64_C(0xbf58476d1ce4e5b9);
  x ^= x >> 27;
  x *= UINT64_C(0x94d049bb133111eb);
  return x ^ (x >> 31);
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

void train_correlation(uint64_t ip, int32_t older, int32_t newer,
                       int32_t next) {
  CorrelationEntry &e = correlations[correlation_index(ip, older, newer)];
  if (e.valid && e.ip == ip && e.older_delta == older &&
      e.newer_delta == newer) {
    if (e.next_delta == next) {
      if (e.confidence < 7) ++e.confidence;
    } else if (e.confidence > 1) {
      --e.confidence;
    } else {
      e.next_delta = next;
      e.confidence = 1;
    }
  } else {
    e.ip = ip;
    e.older_delta = older;
    e.newer_delta = newer;
    e.next_delta = next;
    e.confidence = 1;
    e.valid = 1;
  }
}

bool predict_delta(uint64_t ip, int32_t older, int32_t newer,
                   int32_t &next) {
  const CorrelationEntry &e = correlations[correlation_index(ip, older, newer)];
  if (!e.valid || e.ip != ip || e.older_delta != older ||
      e.newer_delta != newer || e.confidence < 3 || e.next_delta == 0)
    return false;
  next = e.next_delta;
  return true;
}

bool add_delta(uint64_t line, int32_t delta, uint64_t &result) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint32_t>(delta);
    if (line > (UINT64_MAX >> 6) - amount) return false;
    result = line + amount;
    return true;
  }
  if (delta < 0) {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (line < amount) return false;
    result = line - amount;
    return true;
  }
  return false;
}

bool is_tracked(uint64_t line) {
  const TrackEntry &t = tracked[line % TRACK_SIZE];
  return t.valid && t.line == line;
}

void resolve_track(uint64_t line, bool useful) {
  TrackEntry &t = tracked[line % TRACK_SIZE];
  if (!t.valid || t.line != line) return;

  if (useful && t.owner_index < STREAM_SIZE) {
    StreamEntry &s = streams[t.owner_index];
    if (s.valid && s.ip == t.owner_ip) {
      if (s.useful > 200 || s.wasted > 200) {
        s.useful = static_cast<uint8_t>(s.useful / 2);
        s.wasted = static_cast<uint8_t>(s.wasted / 2);
      }
      if (s.useful < 255) ++s.useful;
    }
  }
  t.valid = 0;
}

int observed_delta(uint64_t from, uint64_t to) {
  if (to > from) {
    const uint64_t d = to - from;
    return d <= MAX_DELTA ? static_cast<int>(d) : 0;
  }
  if (to < from) {
    const uint64_t d = from - to;
    return d <= MAX_DELTA ? -static_cast<int>(d) : 0;
  }
  return 0;
}

void issue_target(uint64_t target, uint64_t ip, int owner_index, int distance) {
  if (is_tracked(target) || target > (UINT64_MAX >> 6)) return;
  if (prefetch_line(target << 6, 1) == 0) return;

  TrackEntry &t = tracked[target % TRACK_SIZE];
  t.line = target;
  t.owner_ip = ip;
  t.owner_index = static_cast<uint16_t>(owner_index);
  t.distance = static_cast<uint8_t>(distance);
  t.valid = 1;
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
  TrackEntry &observed = tracked[line % TRACK_SIZE];
  if (observed.valid && observed.line == line)
    resolve_track(line, useful_prefetch != 0);

  const int index = stream_index(ip);
  StreamEntry &s = streams[index];
  if (!s.valid || s.ip != ip) {
    s.ip = ip;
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
  const int32_t delta = observed_delta(s.last_line, line);
  s.last_line = line;

  if (delta == 0) {
    s.older_delta = 0;
    s.newer_delta = 0;
    s.stride = 0;
    s.stride_conf = 0;
    return;
  }

  if (s.older_delta != 0 && s.newer_delta != 0)
    train_correlation(ip, s.older_delta, s.newer_delta, delta);

  if (s.stride == delta) {
    if (s.stride_conf < 7) ++s.stride_conf;
  } else {
    s.stride = delta;
    s.stride_conf = 1;
  }

  s.older_delta = s.newer_delta;
  s.newer_delta = delta;

  int32_t corr_next = 0;
  const bool have_corr = s.older_delta != 0 &&
                         predict_delta(ip, s.older_delta, s.newer_delta, corr_next) &&
                         corr_next >= -MAX_DELTA && corr_next <= MAX_DELTA;

  if (have_corr) {
    int32_t older = s.older_delta;
    int32_t newer = s.newer_delta;
    uint64_t base = line;
    for (int depth = 1; depth <= 2; ++depth) {
      int32_t next = 0;
      if (!predict_delta(ip, older, newer, next) ||
          next < -MAX_DELTA || next > MAX_DELTA)
        break;
      uint64_t target = 0;
      if (!add_delta(base, next, target)) break;
      issue_target(target, ip, index, depth);
      base = target;
      older = newer;
      newer = next;
    }
  } else if (s.stride_conf >= 2) {
    int depth = 2;
    if (s.useful >= 3 && s.useful > s.wasted) depth = 3;
    else if (s.wasted > s.useful + 1) depth = 1;

    uint64_t target = line;
    for (int d = 1; d <= depth; ++d) {
      if (!add_delta(target, s.stride, target)) break;
      issue_target(target, ip, index, d);
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;

  if (evicted_addr == 0) return;
  const uint64_t evicted_line = evicted_addr >> 6;
  TrackEntry &t = tracked[evicted_line % TRACK_SIZE];
  if (!t.valid || t.line != evicted_line) return;

  if (t.owner_index < STREAM_SIZE) {
    StreamEntry &s = streams[t.owner_index];
    if (s.valid && s.ip == t.owner_ip) {
      if (s.useful > 200 || s.wasted > 200) {
        s.useful = static_cast<uint8_t>(s.useful / 2);
        s.wasted = static_cast<uint8_t>(s.wasted / 2);
      }
      if (s.wasted < 255) ++s.wasted;
    }
  }
  t.valid = 0;
}