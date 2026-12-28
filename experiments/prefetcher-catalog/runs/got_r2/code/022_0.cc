#include "pf_api.h"

namespace {
constexpr int STREAMS = 512;
constexpr int TRACKED = 1024;
constexpr int MAX_DEGREE = 4;

struct StreamEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  uint8_t confidence;
  uint8_t useful;
  uint8_t wasted;
  uint8_t boundary_seen;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t valid;
  uint8_t l1;
};

static_assert(sizeof(StreamEntry) * STREAMS + sizeof(TrackEntry) * TRACKED <= 32768,
              "prefetcher metadata exceeds budget");

StreamEntry streams[STREAMS];
TrackEntry tracked[TRACKED];

inline uint64_t track_hash(uint64_t line) {
  line ^= line >> 17;
  line *= UINT64_C(0xed5ad4bb);
  line ^= line >> 11;
  return line % TRACKED;
}

inline TrackEntry &track_slot(uint64_t line) {
  return tracked[track_hash(line)];
}

bool is_tracked(uint64_t line) {
  const TrackEntry &entry = track_slot(line);
  return entry.valid && entry.line == line;
}

void update_feedback(uint16_t owner, uint16_t generation, bool useful) {
  if (owner >= STREAMS) return;
  StreamEntry &stream = streams[owner];
  if (!stream.valid || stream.generation != generation) return;

  if (stream.useful >= 200 || stream.wasted >= 200) {
    stream.useful = static_cast<uint8_t>(stream.useful / 2);
    stream.wasted = static_cast<uint8_t>(stream.wasted / 2);
  }
  if (useful) {
    if (stream.useful != 255) ++stream.useful;
  } else {
    if (stream.wasted != 255) ++stream.wasted;
  }
}

void resolve_line(uint64_t line, bool useful) {
  TrackEntry &entry = track_slot(line);
  if (!entry.valid || entry.line != line) return;
  if (entry.l1) update_feedback(entry.owner, entry.generation, useful);
  entry.valid = 0;
}

int choose_degree(const StreamEntry &stream) {
  const int total = static_cast<int>(stream.useful) + stream.wasted;
  if (total < 6) return 3;
  const int accuracy = 100 * static_cast<int>(stream.useful) / total;
  if (accuracy >= 85) return 4;
  if (accuracy >= 65) return 3;
  if (accuracy >= 45) return 2;
  return 1;
}

bool add_stride(uint64_t line, int32_t stride, uint64_t &target) {
  const uint64_t max_line = UINT64_MAX >> 6;
  if (stride > 0) {
    const uint64_t amount = static_cast<uint32_t>(stride);
    if (line > max_line - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(stride));
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}

bool page_allowed(uint64_t current, uint64_t target, bool boundary_seen) {
  if ((current >> 6) == (target >> 6)) return true;
  return boundary_seen;
}

bool issue(uint64_t target, int owner, const StreamEntry &stream,
           int fill_l1, int &issued) {
  if (issued >= MAX_DEGREE || is_tracked(target)) return false;
  if (prefetch_line(target << 6, fill_l1) == 0) return false;

  if (fill_l1) {
    TrackEntry &entry = track_slot(target);
    entry.line = target;
    entry.owner = static_cast<uint16_t>(owner);
    entry.generation = stream.generation;
    entry.l1 = 1;
    entry.valid = 1;
  }
  ++issued;
  return true;
}

void issue_stride(StreamEntry &stream, int owner, uint64_t line) {
  const int degree = choose_degree(stream);
  int issued = 0;
  uint64_t predicted = line;

  for (int depth = 1; depth <= degree && issued < MAX_DEGREE; ++depth) {
    uint64_t target;
    if (!add_stride(predicted, stream.stride, target)) break;
    if (!page_allowed(line, target, stream.boundary_seen != 0)) break;

    const int fill_l1 = depth <= 2 ? 1 : 0;
    if (!issue(target, owner, stream, fill_l1, issued)) {
      if (is_tracked(target)) {
        predicted = target;
        continue;
      }
      break;
    }
    predicted = target;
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

  if (is_tracked(line)) resolve_line(line, useful_prefetch != 0);

  const int index = static_cast<int>(ip % STREAMS);
  StreamEntry &stream = streams[index];
  if (!stream.valid || stream.tag != ip) {
    const uint16_t next_generation = static_cast<uint16_t>(stream.generation + 1);
    memset(&stream, 0, sizeof(stream));
    stream.tag = ip;
    stream.generation = next_generation;
    stream.last_line = line;
    stream.valid = 1;
    return;
  }

  const uint64_t previous = stream.last_line;
  int64_t delta = 0;
  bool valid_delta = true;
  if (line >= previous) {
    const uint64_t diff = line - previous;
    if (diff > 32767) valid_delta = false;
    else delta = static_cast<int64_t>(diff);
  } else {
    const uint64_t diff = previous - line;
    if (diff > 32767) valid_delta = false;
    else delta = -static_cast<int64_t>(diff);
  }

  if (valid_delta && delta != 0) {
    const bool crossed_page = (line >> 6) != (previous >> 6);
    if (delta == stream.stride) {
      if (stream.confidence < 7) ++stream.confidence;
      if (crossed_page) stream.boundary_seen = 1;
    } else {
      stream.stride = static_cast<int32_t>(delta);
      stream.confidence = 1;
      stream.boundary_seen = static_cast<uint8_t>(crossed_page);
    }
  } else if (!valid_delta) {
    stream.confidence = 0;
    stream.boundary_seen = 0;
  }
  stream.last_line = line;

  if (stream.confidence >= 2 && stream.stride != 0)
    issue_stride(stream, index, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve_line(evicted_addr >> 6, false);
}