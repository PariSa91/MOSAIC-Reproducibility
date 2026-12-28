#include "pf_api.h"

namespace {
constexpr int STREAM_SIZE = 128;
constexpr int TRACK_SIZE = 1024;

struct StreamEntry {
  uint64_t tag;
  uint64_t last_line;
  uint64_t observed;
  uint64_t issued;
  uint8_t count[64];
  int32_t stride;
  uint16_t generation;
  uint8_t useful;
  uint8_t wasted;
  uint8_t confidence;
  uint8_t valid;
  uint8_t last_valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t generation;
  uint8_t owner;
  uint8_t valid;
};

static_assert(sizeof(StreamEntry) * STREAM_SIZE +
                  sizeof(TrackEntry) * TRACK_SIZE <= 32768,
              "prefetcher metadata exceeds budget");

StreamEntry streams[STREAM_SIZE];
TrackEntry tracked[TRACK_SIZE];

inline TrackEntry &track_slot(uint64_t line) {
  return tracked[line % TRACK_SIZE];
}

bool is_tracked(uint64_t line) {
  const TrackEntry &t = track_slot(line);
  return t.valid && t.line == line;
}

void feedback(uint8_t owner, uint16_t generation, bool useful) {
  if (owner >= STREAM_SIZE) return;
  StreamEntry &s = streams[owner];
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

void resolve(uint64_t line, int result) {
  TrackEntry &t = track_slot(line);
  if (!t.valid || t.line != line) return;
  if (result >= 0) feedback(t.owner, t.generation, result != 0);
  t.valid = 0;
}

int adaptive_degree(const StreamEntry &s, int maximum) {
  const int total = static_cast<int>(s.useful) + static_cast<int>(s.wasted);
  if (total >= 4) {
    const int accuracy = 100 * static_cast<int>(s.useful) / total;
    if (accuracy < 20) return 1;
    if (accuracy < 55) return maximum > 1 ? 2 : 1;
    return maximum;
  }
  if (s.wasted >= 3 && s.useful == 0) return 1;
  return maximum > 2 ? 2 : maximum;
}

bool issue_one(StreamEntry &s, int owner, uint64_t target, int fill_l1,
               int &issued_this_call) {
  if (issued_this_call >= 5 || target == 0 || is_tracked(target)) return false;
  if (prefetch_line(target << 6, fill_l1) == 0) return false;
  TrackEntry &t = track_slot(target);
  t.line = target;
  t.owner = static_cast<uint8_t>(owner);
  t.generation = s.generation;
  t.valid = 1;
  ++issued_this_call;
  return true;
}

void issue_stride(StreamEntry &s, int owner, uint64_t line,
                  int &issued_this_call) {
  if (s.confidence < 2 || s.stride == 0) return;
  const int64_t stride = s.stride;
  const uint64_t magnitude = stride < 0
      ? static_cast<uint64_t>(-stride)
      : static_cast<uint64_t>(stride);
  if (magnitude > 64) return;

  const int degree = adaptive_degree(s, 4);
  for (int d = 1; d <= degree && issued_this_call < 5; ++d) {
    uint64_t target;
    if (stride > 0) {
      const uint64_t delta = magnitude * static_cast<uint64_t>(d);
      if (line > UINT64_MAX - delta) break;
      target = line + delta;
    } else {
      const uint64_t delta = magnitude * static_cast<uint64_t>(d);
      if (line < delta) break;
      target = line - delta;
    }
    const int fill_l1 = (d <= 2) ? 1 : 0;
    if (!issue_one(s, owner, target, fill_l1, issued_this_call) &&
        issued_this_call == 0)
      continue;
  }
}

void issue_footprint(StreamEntry &s, int owner, uint64_t line,
                     int &issued_this_call, int maximum) {
  const int degree = adaptive_degree(s, maximum);
  const unsigned current_offset = static_cast<unsigned>(line & 63);
  uint64_t selected = 0;

  for (int n = 0; n < degree && issued_this_call < 5; ++n) {
    int best_offset = -1;
    int best_count = 1;
    int best_distance = 100;
    for (int offset = static_cast<int>(current_offset) + 1; offset < 64; ++offset) {
      const uint64_t bit = UINT64_C(1) << offset;
      if ((s.observed & bit) || (s.issued & bit) || (selected & bit) ||
          s.count[offset] < 2)
        continue;
      const int distance = offset - static_cast<int>(current_offset);
      if (static_cast<int>(s.count[offset]) > best_count ||
          (static_cast<int>(s.count[offset]) == best_count &&
           distance < best_distance)) {
        best_offset = offset;
        best_count = s.count[offset];
        best_distance = distance;
      }
    }
    if (best_offset < 0) break;
    const uint64_t bit = UINT64_C(1) << best_offset;
    selected |= bit;
    const uint64_t target = (line & ~UINT64_C(63)) +
                            static_cast<uint64_t>(best_offset);
    if (is_tracked(target)) continue;
    const int fill_l1 = (best_distance <= 2) ? 1 : 0;
    if (issue_one(s, owner, target, fill_l1, issued_this_call))
      s.issued |= bit;
  }
}

void train_footprint(StreamEntry &s) {
  uint64_t bits = s.observed;
  while (bits) {
    const unsigned offset = static_cast<unsigned>(__builtin_ctzll(bits));
    if (s.count[offset] < 3) ++s.count[offset];
    bits &= bits - 1;
  }
}
}  // namespace

void pf_init() {
  memset(streams, 0, sizeof(streams));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  // A demand miss may simply have beaten an outstanding prefetch. Retire its
  // tracker without counting it as wasted; useful hits provide positive feedback.
  if (is_tracked(line)) resolve(line, useful_prefetch ? 1 : -1);

  const int index = static_cast<int>(ip % STREAM_SIZE);
  StreamEntry &s = streams[index];
  const uint64_t page = line >> 6;
  const uint64_t previous_page = s.last_line >> 6;

  if (!s.valid || s.tag != ip) {
    const uint16_t next_generation = static_cast<uint16_t>(s.generation + 1);
    memset(&s, 0, sizeof(s));
    s.tag = ip;
    s.generation = next_generation;
    s.valid = 1;
  } else if (s.last_valid && previous_page != page) {
    train_footprint(s);
    s.observed = 0;
    s.issued = 0;
  }

  if (s.last_valid) {
    const uint64_t previous = s.last_line;
    int32_t new_stride = 0;
    if (line >= previous && line - previous <= 64)
      new_stride = static_cast<int32_t>(line - previous);
    else if (line < previous && previous - line <= 64)
      new_stride = -static_cast<int32_t>(previous - line);

    if (new_stride != 0) {
      if (new_stride == s.stride) {
        if (s.confidence < 3) ++s.confidence;
      } else {
        s.stride = new_stride;
        s.confidence = 1;
      }
    }
  }

  s.observed |= UINT64_C(1) << (line & 63);
  int issued_this_call = 0;
  if (s.confidence >= 2 && s.stride != 0) {
    issue_stride(s, index, line, issued_this_call);
    // Use the learned page footprint as a small complement to stride prediction.
    issue_footprint(s, index, line, issued_this_call, 1);
  } else {
    issue_footprint(s, index, line, issued_this_call, 2);
  }
  s.last_line = line;
  s.last_valid = 1;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve(evicted_addr >> 6, 0);
}