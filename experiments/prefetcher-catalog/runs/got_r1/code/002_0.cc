#include "pf_api.h"

namespace {
constexpr unsigned PC_BITS = 9;
constexpr unsigned PC_ENTRIES = 1u << PC_BITS;
constexpr unsigned TRACK_ENTRIES = 512;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 4;
constexpr uint16_t NO_OWNER = 0xffff;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t degree;
  uint8_t outcomes;
  uint8_t useful;
  uint16_t generation;
  bool valid;
};

// A record with state != 0 tracks a pending or resident prefetch.
struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry pending[TRACK_ENTRIES];
TrackEntry resident[TRACK_ENTRIES];

inline size_t pc_index(uint64_t ip) {
  return static_cast<size_t>(ip) & (PC_ENTRIES - 1);
}

inline size_t track_index(uint64_t line) {
  // Multiplicative hash to spread the commonly aligned physical line numbers.
  return static_cast<size_t>((line * 11400714819323198485ull) >> 55) & (TRACK_ENTRIES - 1);
}

inline bool matches(const TrackEntry& r, uint64_t line) {
  return r.state != 0 && r.line == line;
}

inline bool tracked(uint64_t line) {
  const size_t slot = track_index(line);
  return matches(pending[slot], line) || matches(resident[slot], line);
}

void record_outcome(uint16_t owner, uint16_t generation, bool was_useful) {
  if (owner >= PC_ENTRIES)
    return;
  PcEntry& e = pc_table[owner];
  if (!e.valid || e.generation != generation)
    return;

  if (e.outcomes < 255)
    ++e.outcomes;
  if (was_useful && e.useful < 255)
    ++e.useful;

  if (e.outcomes >= 8) {
    if (e.useful >= 6 && e.degree < MAX_DEGREE)
      ++e.degree;
    else if (e.useful <= 3 && e.degree > MIN_DEGREE)
      --e.degree;
    e.outcomes = 0;
    e.useful = 0;
  }
}

void clear_record(TrackEntry& r) {
  r.state = 0;
  r.owner = NO_OWNER;
  r.generation = 0;
}

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t& target) {
  const int64_t delta = static_cast<int64_t>(stride) * distance;
  if (delta < 0) {
    const uint64_t magnitude = static_cast<uint64_t>(-delta);
    if (line < magnitude)
      return false;
    target = line - magnitude;
  } else {
    const uint64_t magnitude = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - magnitude)
      return false;
    target = line + magnitude;
  }
  // One physical page contains 64 cache lines.
  return (target >> 6) == (line >> 6);
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(pending, 0, sizeof(pending));
  memset(resident, 0, sizeof(resident));
  for (unsigned i = 0; i < TRACK_ENTRIES; ++i) {
    pending[i].owner = NO_OWNER;
    resident[i].owner = NO_OWNER;
  }
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    TrackEntry& r = resident[track_index(line)];
    if (matches(r, line)) {
      record_outcome(r.owner, r.generation, true);
      clear_record(r);
    }
  }

  const size_t index = pc_index(ip);
  PcEntry& e = pc_table[index];
  if (!e.valid || e.tag != ip) {
    const uint16_t next_generation = static_cast<uint16_t>(e.generation + 1);
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    e.degree = 3;
    e.generation = next_generation;
    return;
  }

  const int64_t diff = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (diff == 0) {
    e.confidence = 0;
    e.stride = 0;
  } else if (diff < INT32_MIN || diff > INT32_MAX) {
    e.confidence = 0;
    e.stride = 0;
  } else {
    const int32_t stride = static_cast<int32_t>(diff);
    if (stride == e.stride) {
      if (e.confidence < 3)
        ++e.confidence;
    } else {
      e.stride = stride;
      e.confidence = 1;
    }

    if (e.confidence >= 2) {
      for (int d = 1; d <= e.degree; ++d) {
        uint64_t target;
        if (!make_target(line, stride, d, target))
          break;
        if (tracked(target))
          continue;
        if (prefetch_line(target << 6, 1) == 0)
          break;

        TrackEntry& r = pending[track_index(target)];
        r.line = target;
        r.owner = static_cast<uint16_t>(index);
        r.generation = e.generation;
        r.state = 1;
      }
    }
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry& old = resident[track_index(evicted_line)];
    if (matches(old, evicted_line)) {
      record_outcome(old.owner, old.generation, false);
      clear_record(old);
    }
  }

  const uint64_t line = addr >> 6;
  const size_t slot = track_index(line);
  if (prefetch) {
    uint16_t owner = NO_OWNER;
    uint16_t generation = 0;
    TrackEntry& request = pending[slot];
    if (matches(request, line)) {
      owner = request.owner;
      generation = request.generation;
      clear_record(request);
    }
    TrackEntry& r = resident[slot];
    r.line = line;
    r.owner = owner;
    r.generation = generation;
    r.state = 1;
  } else {
    if (matches(pending[slot], line))
      clear_record(pending[slot]);
    if (matches(resident[slot], line))
      clear_record(resident[slot]);
  }
}