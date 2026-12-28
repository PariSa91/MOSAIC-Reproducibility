#include "pf_api.h"

namespace {
constexpr int STREAMS = 256;
constexpr int TRACK_SIZE = 1024;
constexpr int MAX_STRIDE = 4096;
constexpr int MAX_DEGREE = 5;
constexpr uint64_t MAX_LINE = UINT64_MAX >> 6;

struct Stream {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  uint8_t confidence;
  uint8_t useful;
  uint8_t wasted;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t valid;
};

static_assert(sizeof(Stream) * STREAMS + sizeof(TrackEntry) * TRACK_SIZE <= 32768,
              "prefetcher metadata exceeds budget");

Stream streams[STREAMS];
TrackEntry tracked[TRACK_SIZE];

inline TrackEntry &track_slot(uint64_t line) {
  return tracked[line % TRACK_SIZE];
}

void feedback(uint16_t owner, uint16_t generation, bool useful) {
  if (owner >= STREAMS) return;
  Stream &s = streams[owner];
  if (!s.valid || s.generation != generation) return;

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

void resolve(uint64_t line, bool useful) {
  TrackEntry &t = track_slot(line);
  if (!t.valid || t.line != line) return;
  feedback(t.owner, t.generation, useful);
  t.valid = 0;
}

int prediction_degree(const Stream &s) {
  const int samples = static_cast<int>(s.useful) + static_cast<int>(s.wasted);
  if (samples < 4) return 2;
  const int accuracy = 100 * static_cast<int>(s.useful) / samples;
  if (accuracy < 35) return 1;
  if (accuracy < 65) return 2;
  if (accuracy < 85) return 3;
  return MAX_DEGREE;
}

bool issue_one(Stream &s, int owner, uint64_t target, int fill_l1) {
  if (target > MAX_LINE) return false;

  TrackEntry &t = track_slot(target);
  if (t.valid && t.line == target) return true;
  if (t.valid) {
    feedback(t.owner, t.generation, false);
    t.valid = 0;
  }

  if (prefetch_line(target << 6, fill_l1) == 0) return false;
  t.line = target;
  t.owner = static_cast<uint16_t>(owner);
  t.generation = s.generation;
  t.valid = 1;
  return true;
}

void issue_predictions(Stream &s, int owner, uint64_t line) {
  if (s.confidence < 2 || s.stride == 0) return;

  const int degree = prediction_degree(s);
  for (int step = 1; step <= degree; ++step) {
    uint64_t target = line;
    if (s.stride > 0) {
      const uint64_t amount = static_cast<uint64_t>(s.stride) * step;
      if (target > MAX_LINE - amount) break;
      target += amount;
    } else {
      const uint64_t amount = static_cast<uint64_t>(-s.stride) * step;
      if (target < amount) break;
      target -= amount;
    }

    // Keep near predictions in L1D and use L2 for the farther lookahead.
    if (!issue_one(s, owner, target, step <= 2 ? 1 : 0)) break;
  }
}

bool get_stride(uint64_t current, uint64_t previous, int32_t &stride) {
  if (current > previous) {
    const uint64_t distance = current - previous;
    if (distance > MAX_STRIDE) return false;
    stride = static_cast<int32_t>(distance);
    return true;
  }
  if (current < previous) {
    const uint64_t distance = previous - current;
    if (distance > MAX_STRIDE) return false;
    stride = -static_cast<int32_t>(distance);
    return true;
  }
  return false;
}
}  // namespace

void pf_init() {
  memset(streams, 0, sizeof(streams));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;

  TrackEntry &accessed = track_slot(line);
  if (accessed.valid && accessed.line == line) {
    // A demand that did not consume the prefetch makes the outstanding request
    // redundant (for example, when the demand won a race to fill the line).
    resolve(line, useful_prefetch != 0);
  }

  const int index = static_cast<int>(ip % STREAMS);
  Stream &s = streams[index];
  if (!s.valid || s.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(s.generation + 1);
    if (generation == 0) generation = 1;
    memset(&s, 0, sizeof(s));
    s.tag = ip;
    s.generation = generation;
    s.last_line = line;
    s.valid = 1;
    return;
  }

  int32_t observed_stride = 0;
  if (!get_stride(line, s.last_line, observed_stride)) {
    s.stride = 0;
    s.confidence = 0;
    s.last_line = line;
    return;
  }

  if (observed_stride == s.stride) {
    if (s.confidence < 15) ++s.confidence;
  } else {
    s.stride = observed_stride;
    s.confidence = 1;
  }
  s.last_line = line;

  // cache_hit is intentionally not used to suppress training: hits are still
  // useful observations of the access stream and can seed timely lookahead.
  (void)cache_hit;
  issue_predictions(s, index, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve(evicted_addr >> 6, false);
}