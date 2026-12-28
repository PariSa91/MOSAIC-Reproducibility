#include "pf_api.h"

namespace {
constexpr int STREAM_SIZE = 128;
constexpr int TRACK_SIZE = 1024;
constexpr int MAX_ISSUES_PER_ACCESS = 4;
constexpr uint64_t LINE_MASK = UINT64_C(63);
constexpr uint64_t PAGE_MASK = ~LINE_MASK;
constexpr uint64_t UMAX = ~uint64_t(0);

struct StreamEntry {
  uint64_t tag;
  uint64_t last_line;
  uint64_t observed;
  uint64_t issued;
  uint8_t frequency[16];  // Four saturating 2-bit counters per byte.
  int32_t stride;
  uint16_t generation;
  uint8_t useful[2];
  uint8_t wasted[2];
  uint8_t confidence;
  uint8_t valid;
  uint8_t last_valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t generation;
  uint8_t owner;
  uint8_t kind;  // 0: stride, 1: footprint
  uint8_t valid;
};

static_assert(sizeof(StreamEntry) * STREAM_SIZE +
                  sizeof(TrackEntry) * TRACK_SIZE <= 32768,
              "prefetcher metadata exceeds budget");

StreamEntry streams[STREAM_SIZE];
TrackEntry tracked[TRACK_SIZE];

inline TrackEntry &track_slot(uint64_t line) {
  return tracked[(line * UINT64_C(11400714819323198485)) % TRACK_SIZE];
}

bool is_tracked(uint64_t line) {
  const TrackEntry &t = track_slot(line);
  return t.valid && t.line == line;
}

uint8_t get_frequency(const StreamEntry &s, unsigned offset) {
  return static_cast<uint8_t>((s.frequency[offset >> 2] >> ((offset & 3) * 2)) & 3);
}

void increment_frequency(StreamEntry &s, unsigned offset) {
  const unsigned shift = (offset & 3) * 2;
  uint8_t &cell = s.frequency[offset >> 2];
  const uint8_t value = static_cast<uint8_t>((cell >> shift) & 3);
  if (value < 3) cell = static_cast<uint8_t>(cell + (1u << shift));
}

void train_footprint(StreamEntry &s) {
  uint64_t bits = s.observed;
  while (bits != 0) {
    unsigned offset = 0;
    uint64_t probe = bits;
    while ((probe & 1) == 0) {
      ++offset;
      probe >>= 1;
    }
    increment_frequency(s, offset);
    bits &= bits - 1;
  }
}

void feedback(uint8_t owner, uint16_t generation, uint8_t kind, bool useful) {
  if (owner >= STREAM_SIZE || kind > 1) return;
  StreamEntry &s = streams[owner];
  if (!s.valid || s.generation != generation) return;

  const unsigned total = static_cast<unsigned>(s.useful[kind]) + s.wasted[kind];
  if (total >= 220) {
    s.useful[kind] = static_cast<uint8_t>(s.useful[kind] / 2);
    s.wasted[kind] = static_cast<uint8_t>(s.wasted[kind] / 2);
  }
  if (useful) {
    if (s.useful[kind] != 255) ++s.useful[kind];
  } else {
    if (s.wasted[kind] != 255) ++s.wasted[kind];
  }
}

void resolve(uint64_t line, int result) {
  TrackEntry &t = track_slot(line);
  if (!t.valid || t.line != line) return;
  if (result >= 0) feedback(t.owner, t.generation, t.kind, result != 0);
  t.valid = 0;
}

int adaptive_degree(const StreamEntry &s, unsigned kind, int maximum) {
  const unsigned total = static_cast<unsigned>(s.useful[kind]) + s.wasted[kind];
  if (total < 6) return maximum > 2 ? 2 : maximum;
  const unsigned accuracy = 100u * s.useful[kind] / total;
  if (accuracy < 25) return 0;
  if (accuracy < 45) return 1;
  if (accuracy < 65) return maximum > 2 ? 2 : maximum;
  return maximum;
}

bool issue_one(StreamEntry &s, int owner, uint64_t target, uint8_t kind,
               int fill_l1, int &issued_this_call) {
  if (issued_this_call >= MAX_ISSUES_PER_ACCESS || target == 0 ||
      is_tracked(target))
    return false;
  if (prefetch_line(target << 6, fill_l1) == 0) return false;

  TrackEntry &t = track_slot(target);
  t.line = target;
  t.owner = static_cast<uint8_t>(owner);
  t.generation = s.generation;
  t.kind = kind;
  t.valid = 1;
  ++issued_this_call;
  return true;
}

void issue_stride(StreamEntry &s, int owner, uint64_t line,
                  int &issued_this_call) {
  if (s.confidence < 2 || s.stride == 0) return;

  const int degree = adaptive_degree(s, 0, 4);
  if (degree == 0) return;
  const int64_t stride = s.stride;
  const uint64_t magnitude = stride < 0
      ? static_cast<uint64_t>(-stride)
      : static_cast<uint64_t>(stride);
  if (magnitude > 64) return;

  for (int d = 1; d <= degree && issued_this_call < MAX_ISSUES_PER_ACCESS; ++d) {
    const uint64_t delta = magnitude * static_cast<uint64_t>(d);
    uint64_t target;
    if (stride > 0) {
      if (line > UMAX - delta) break;
      target = line + delta;
    } else {
      if (line < delta) break;
      target = line - delta;
    }
    // Do not assume that adjacent physical pages are contiguous.
    if ((target & PAGE_MASK) != (line & PAGE_MASK)) break;
    issue_one(s, owner, target, 0, d <= 2 ? 1 : 0, issued_this_call);
  }
}

void issue_footprint(StreamEntry &s, int owner, uint64_t line,
                     int &issued_this_call) {
  int degree = adaptive_degree(s, 1, 2);
  if (degree == 0) return;

  const int current = static_cast<int>(line & LINE_MASK);
  const bool descending = s.confidence >= 2 && s.stride < 0;
  const uint64_t page_base = line & PAGE_MASK;
  for (int n = 0; n < degree && issued_this_call < MAX_ISSUES_PER_ACCESS; ++n) {
    int best = -1;
    int best_count = 1;
    int best_distance = 100;

    for (int offset = 0; offset < 64; ++offset) {
      const uint64_t bit = UINT64_C(1) << offset;
      if ((s.observed & bit) || (s.issued & bit) || get_frequency(s, offset) < 2)
        continue;
      if (descending ? offset >= current : offset <= current) continue;
      const int distance = offset > current ? offset - current : current - offset;
      const int count = get_frequency(s, offset);
      if (count > best_count || (count == best_count && distance < best_distance)) {
        best = offset;
        best_count = count;
        best_distance = distance;
      }
    }
    if (best < 0) break;

    const uint64_t bit = UINT64_C(1) << best;
    const uint64_t target = page_base + static_cast<uint64_t>(best);
    if (issue_one(s, owner, target, 1, best_distance <= 2 ? 1 : 0,
                  issued_this_call))
      s.issued |= bit;
    else if (is_tracked(target))
      s.issued |= bit;
    else
      break;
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

  // A demand can arrive before its prefetch; do not count that race as waste.
  if (is_tracked(line)) resolve(line, useful_prefetch ? 1 : -1);

  const int index = static_cast<int>(ip % STREAM_SIZE);
  StreamEntry &s = streams[index];
  const uint64_t page = line >> 6;

  if (!s.valid || s.tag != ip) {
    const uint16_t next_generation = static_cast<uint16_t>(s.generation + 1);
    memset(&s, 0, sizeof(s));
    s.tag = ip;
    s.generation = next_generation;
    s.valid = 1;
  } else if (s.last_valid && (s.last_line >> 6) != page) {
    train_footprint(s);
    s.observed = 0;
    s.issued = 0;
  }

  if (s.last_valid && (s.last_line >> 6) == page) {
    const uint64_t previous = s.last_line;
    int32_t new_stride = 0;
    if (line > previous && line - previous <= 64)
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

  s.observed |= UINT64_C(1) << (line & LINE_MASK);
  int issued_this_call = 0;
  issue_stride(s, index, line, issued_this_call);
  issue_footprint(s, index, line, issued_this_call);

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