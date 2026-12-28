#include "pf_api.h"

namespace {
constexpr int STREAM_SIZE = 128;
constexpr int TRACK_SIZE = 1024;

struct StreamEntry {
  uint64_t tag;
  uint64_t last_line;
  uint64_t observed;
  uint64_t page;
  uint64_t issued;
  int64_t stride;
  uint8_t count[64];
  uint8_t useful;
  uint8_t wasted;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner_index;
  uint8_t valid;
  uint8_t kind;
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

void resolve_tracked(uint64_t line, bool useful) {
  TrackEntry &t = track_slot(line);
  if (!t.valid || t.line != line) return;

  const uint16_t index = t.owner_index;
  if (index < STREAM_SIZE) {
    StreamEntry &s = streams[index];
    if (s.valid) {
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

void train_footprint(StreamEntry &s) {
  uint64_t bits = s.observed;
  while (bits) {
    const unsigned offset = static_cast<unsigned>(__builtin_ctzll(bits));
    if (s.count[offset] < 3) ++s.count[offset];
    bits &= bits - 1;
  }
}

int stride_degree(const StreamEntry &s) {
  if (s.wasted >= 5 && s.useful == 0) return 0;
  if (s.wasted > s.useful + 2) return 1;
  return (s.useful >= 2 && s.useful > s.wasted) ? 3 : 2;
}

void issue_stride(StreamEntry &s, int owner_index, uint64_t line) {
  if (s.confidence < 2 || s.stride == 0) return;
  const uint64_t magnitude = s.stride < 0
                                 ? static_cast<uint64_t>(-(s.stride + 1)) + 1
                                 : static_cast<uint64_t>(s.stride);
  if (magnitude > 64) return;

  const int degree = stride_degree(s);
  if (degree == 0) return;
  for (int d = 1; d <= degree; ++d) {
    const int64_t target_signed = static_cast<int64_t>(line) + s.stride * d;
    if (target_signed < 0) break;
    const uint64_t target = static_cast<uint64_t>(target_signed);
    if (is_tracked(target)) continue;
    if (prefetch_line(target << 6, 1) == 0) break;

    TrackEntry &t = track_slot(target);
    t.line = target;
    t.owner_index = static_cast<uint16_t>(owner_index);
    t.kind = 1;
    t.valid = 1;
  }
}

void issue_footprint(StreamEntry &s, int owner_index, uint64_t line) {
  if (s.wasted >= 5 && s.useful == 0) return;
  const int degree = (s.useful >= 2 && s.useful > s.wasted) ? 2 : 1;
  uint64_t selected = 0;
  const unsigned current_offset = static_cast<unsigned>(line & 63);

  for (int issued = 0; issued < degree; ++issued) {
    int best_offset = -1;
    int best_count = 1;
    int best_distance = 100;

    for (int offset = 0; offset < 64; ++offset) {
      const uint64_t bit = UINT64_C(1) << offset;
      if ((s.observed & bit) || (s.issued & bit) || (selected & bit) ||
          s.count[offset] < 2)
        continue;
      const int distance = offset > static_cast<int>(current_offset)
                               ? offset - static_cast<int>(current_offset)
                               : static_cast<int>(current_offset) - offset;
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
    if (prefetch_line(target << 6, 1) == 0) break;

    s.issued |= bit;
    TrackEntry &t = track_slot(target);
    t.line = target;
    t.owner_index = static_cast<uint16_t>(owner_index);
    t.kind = 2;
    t.valid = 1;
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
  if (useful_prefetch) resolve_tracked(line, true);
  else if (is_tracked(line)) resolve_tracked(line, false);

  const int index = static_cast<int>(ip % STREAM_SIZE);
  StreamEntry &s = streams[index];
  const uint64_t page = line >> 6;

  if (!s.valid || s.tag != ip) {
    memset(&s, 0, sizeof(s));
    s.tag = ip;
    s.page = page;
    s.valid = 1;
  } else if (s.page != page) {
    train_footprint(s);
    s.page = page;
    s.observed = 0;
    s.issued = 0;
  }

  const int64_t new_stride = static_cast<int64_t>(line) -
                             static_cast<int64_t>(s.last_line);
  if (s.last_line != 0 && new_stride != 0) {
    if (new_stride == s.stride) {
      if (s.confidence < 3) ++s.confidence;
    } else {
      s.stride = new_stride;
      s.confidence = 1;
    }
  }

  s.observed |= UINT64_C(1) << (line & 63);
  const bool confident_stride = s.confidence >= 2 && s.stride != 0;
  if (confident_stride) issue_stride(s, index, line);
  else issue_footprint(s, index, line);
  s.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve_tracked(evicted_addr >> 6, false);
}