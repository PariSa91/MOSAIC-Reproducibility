#include "pf_api.h"

namespace {
constexpr int STREAM_SIZE = 192;
constexpr int TRACK_SIZE = 512;

struct StreamEntry {
  uint64_t tag;
  uint64_t page;
  uint64_t observed;
  uint8_t count[64];
  uint8_t useful;
  uint8_t wasted;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint16_t owner_index;
  uint8_t valid;
};

static_assert(sizeof(StreamEntry) * STREAM_SIZE +
              sizeof(TrackEntry) * TRACK_SIZE <= 32768,
              "prefetcher metadata exceeds budget");

StreamEntry streams[STREAM_SIZE];
TrackEntry tracked[TRACK_SIZE];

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

bool is_tracked(uint64_t line) {
  const TrackEntry &t = tracked[line % TRACK_SIZE];
  return t.valid && t.line == line;
}

void train_page_footprint(StreamEntry &s) {
  uint64_t bits = s.observed;
  while (bits != 0) {
    const unsigned offset = static_cast<unsigned>(__builtin_ctzll(bits));
    if (s.count[offset] < 3) ++s.count[offset];
    bits &= bits - 1;
  }
}

void issue_footprint(StreamEntry &s, int owner_index, uint64_t ip,
                     uint64_t current_line) {
  int degree = 1;
  if (s.useful >= 2 && s.useful > s.wasted) degree = 2;
  if (s.wasted >= 3 && s.wasted > s.useful) return;

  uint64_t selected = 0;
  for (int issued = 0; issued < degree; ++issued) {
    int best_offset = -1;
    int best_score = 1;
    int best_distance = 100;
    const unsigned current_offset = static_cast<unsigned>(current_line & 63);

    for (int offset = 0; offset < 64; ++offset) {
      const uint64_t bit = UINT64_C(1) << offset;
      if ((s.observed & bit) || (selected & bit) || s.count[offset] < 2)
        continue;
      const int distance = offset > static_cast<int>(current_offset)
                               ? offset - static_cast<int>(current_offset)
                               : static_cast<int>(current_offset) - offset;
      if (static_cast<int>(s.count[offset]) > best_score ||
          (static_cast<int>(s.count[offset]) == best_score &&
           distance < best_distance)) {
        best_offset = offset;
        best_score = s.count[offset];
        best_distance = distance;
      }
    }
    if (best_offset < 0) break;

    const uint64_t bit = UINT64_C(1) << best_offset;
    selected |= bit;
    const uint64_t target = (current_line & ~UINT64_C(63)) +
                            static_cast<uint64_t>(best_offset);
    if (is_tracked(target)) continue;
    if (prefetch_line(target << 6, 1) == 0) break;

    TrackEntry &t = tracked[target % TRACK_SIZE];
    t.line = target;
    t.owner_ip = ip;
    t.owner_index = static_cast<uint16_t>(owner_index);
    t.valid = 1;
  }
}
}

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
    train_page_footprint(s);
    s.page = page;
    s.observed = 0;
  }

  s.observed |= UINT64_C(1) << (line & 63);
  issue_footprint(s, index, ip, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve_tracked(evicted_addr >> 6, false);
}