#include "pf_api.h"

namespace {
constexpr int STREAMS = 512;
constexpr int TRACKED = 1024;
constexpr int MAX_DEGREE = 4;

struct StreamEntry {
  uint64_t tag;
  uint64_t last_line;
  int16_t stride;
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

inline bool is_tracked(uint64_t line) {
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

void resolve_line(uint64_t line, bool useful, bool record_outcome) {
  TrackEntry &entry = track_slot(line);
  if (!entry.valid || entry.line != line) return;
  if (record_outcome)
    update_feedback(entry.owner, entry.generation, useful);
  entry.valid = 0;
}

int accuracy(const StreamEntry &stream) {
  const int total = static_cast<int>(stream.useful) + stream.wasted;
  if (total == 0) return 75;
  return 100 * static_cast<int>(stream.useful) / total;
}

int choose_degree(const StreamEntry &stream) {
  const int total = static_cast<int>(stream.useful) + stream.wasted;
  if (total >= 8 && accuracy(stream) < 40) return 1;
  if (stream.confidence >= 6 && total >= 4 && accuracy(stream) >= 80) return 4;
  if (stream.confidence >= 4 && (total < 8 || accuracy(stream) >= 65)) return 3;
  return 2;
}

bool add_stride(uint64_t line, int16_t stride, uint64_t &target) {
  const uint64_t max_line = UINT64_MAX >> 6;
  if (stride > 0) {
    const uint64_t amount = static_cast<uint16_t>(stride);
    if (line > max_line - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int32_t>(stride));
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}

void issue_stride(StreamEntry &stream, int owner, uint64_t line) {
  const int degree = choose_degree(stream);
  const int l1_depth = (degree >= 4 && accuracy(stream) >= 80) ? 2 : 1;
  uint64_t predicted = line;
  int accepted = 0;

  for (int depth = 1; depth <= degree && accepted < MAX_DEGREE; ++depth) {
    uint64_t target;
    if (!add_stride(predicted, stream.stride, target)) break;

    // Permit physical page crossings only after this stride has crossed one in the trace.
    if ((target >> 6) != (line >> 6) && !stream.boundary_seen) break;
    predicted = target;

    if (is_tracked(target)) continue;
    const int fill_l1 = depth <= l1_depth ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) == 0) break;

    if (fill_l1) {
      TrackEntry &entry = track_slot(target);
      entry.line = target;
      entry.owner = static_cast<uint16_t>(owner);
      entry.generation = stream.generation;
      entry.valid = 1;
    }
    ++accepted;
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

  resolve_line(line, useful_prefetch != 0, useful_prefetch != 0);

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

  if (line == stream.last_line) return;

  const uint64_t previous = stream.last_line;
  int64_t delta = 0;
  bool valid_delta = true;
  if (line > previous) {
    const uint64_t diff = line - previous;
    if (diff > 32767) valid_delta = false;
    else delta = static_cast<int64_t>(diff);
  } else {
    const uint64_t diff = previous - line;
    if (diff > 32767) valid_delta = false;
    else delta = -static_cast<int64_t>(diff);
  }

  if (!valid_delta) {
    stream.confidence = 0;
    stream.boundary_seen = 0;
  } else {
    const bool crossed_page = (line >> 6) != (previous >> 6);
    if (delta == stream.stride) {
      if (stream.confidence < 7) ++stream.confidence;
      if (crossed_page) stream.boundary_seen = 1;
    } else {
      stream.stride = static_cast<int16_t>(delta);
      stream.confidence = 1;
      stream.boundary_seen = 0;
    }
  }
  stream.last_line = line;

  if (stream.confidence >= 2 && stream.stride != 0)
    issue_stride(stream, index, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) resolve_line(evicted_addr >> 6, false, true);
  // A demand fill supersedes a tracked prefetch that had not become a useful hit.
  if (!prefetch) resolve_line(addr >> 6, false, false);
}