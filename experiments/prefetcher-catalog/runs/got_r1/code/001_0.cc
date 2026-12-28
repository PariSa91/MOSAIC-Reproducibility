#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 832;
constexpr int TRACK_ENTRIES = 1024;
constexpr uint8_t MIN_DEGREE = 1;
constexpr uint8_t MAX_DEGREE = 3;
constexpr uint16_t NO_OWNER = 0xffff;
constexpr uint8_t PENDING = 1;
constexpr uint8_t RESIDENT = 2;

// 24 bytes per entry: the PC table and tracker together use 32,256 bytes.
struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int16_t stride;
  uint8_t outcomes;
  uint8_t useful;
  uint8_t confidence;
  uint8_t degree;
  uint8_t generation;
  uint8_t valid;
};
static_assert(sizeof(PcEntry) == 24, "unexpected PC-entry size");

PcEntry pc_table[PC_ENTRIES];
uint64_t tracked_line[TRACK_ENTRIES];
uint16_t tracked_owner[TRACK_ENTRIES];
uint8_t tracked_generation[TRACK_ENTRIES];
uint8_t tracked_state[TRACK_ENTRIES];

inline size_t pc_slot(uint64_t ip) {
  return static_cast<size_t>(ip % PC_ENTRIES);
}

inline size_t line_slot(uint64_t line) {
  // Multiplicative hashing spreads nearby sequential lines across the tracker.
  return static_cast<size_t>((line * 11400714819323198485ull) >> 54);
}

void record_outcome(uint16_t owner, uint8_t generation, bool was_useful) {
  if (owner >= PC_ENTRIES)
    return;
  PcEntry& e = pc_table[owner];
  if (!e.valid || e.generation != generation)
    return;

  if (e.outcomes < 12) {
    ++e.outcomes;
    if (was_useful)
      ++e.useful;
  }
  if (e.outcomes == 12) {
    if (e.useful <= 6 && e.degree > MIN_DEGREE)
      --e.degree;
    else if (e.useful >= 10 && e.degree < MAX_DEGREE)
      ++e.degree;
    e.outcomes = 0;
    e.useful = 0;
  }
}

bool tracked(uint64_t line) {
  const size_t slot = line_slot(line);
  return tracked_state[slot] != 0 && tracked_line[slot] == line;
}

void remember(uint64_t line, uint16_t owner, uint8_t generation, uint8_t state) {
  const size_t slot = line_slot(line);
  tracked_line[slot] = line;
  tracked_owner[slot] = owner;
  tracked_generation[slot] = generation;
  tracked_state[slot] = state;
}

void clear_if_line(uint64_t line) {
  const size_t slot = line_slot(line);
  if (tracked_state[slot] != 0 && tracked_line[slot] == line)
    tracked_state[slot] = 0;
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(tracked_line, 0, sizeof(tracked_line));
  memset(tracked_owner, 0xff, sizeof(tracked_owner));
  memset(tracked_generation, 0, sizeof(tracked_generation));
  memset(tracked_state, 0, sizeof(tracked_state));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    const size_t slot = line_slot(line);
    if (tracked_state[slot] == RESIDENT && tracked_line[slot] == line) {
      record_outcome(tracked_owner[slot], tracked_generation[slot], true);
      tracked_state[slot] = 0;
    }
  }

  const size_t index = pc_slot(ip);
  PcEntry& e = pc_table[index];
  if (!e.valid || e.tag != ip) {
    const uint8_t next_generation = static_cast<uint8_t>(e.generation + 1);
    memset(&e, 0, sizeof(e));
    e.tag = ip;
    e.last_line = line;
    e.degree = MAX_DEGREE;
    e.generation = next_generation;
    e.valid = 1;
    return;
  }

  const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (delta == 0) {
    e.stride = 0;
    e.confidence = 0;
  } else if (delta < -32767 || delta > 32767) {
    e.stride = 0;
    e.confidence = 0;
  } else {
    const int16_t stride = static_cast<int16_t>(delta);
    if (stride == e.stride) {
      if (e.confidence < 3)
        ++e.confidence;
    } else {
      e.stride = stride;
      e.confidence = 1;
    }

    if (e.confidence >= 2) {
      for (int d = 1; d <= e.degree; ++d) {
        const int64_t target_signed = static_cast<int64_t>(line) + delta * d;
        if (target_signed < 0)
          break;
        const uint64_t target = static_cast<uint64_t>(target_signed);
        if ((target >> 6) != (line >> 6))
          break;
        if (tracked(target))
          continue;
        if (prefetch_line(target << 6, 1) == 0)
          break;
        remember(target, static_cast<uint16_t>(index), e.generation, PENDING);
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
    const size_t slot = line_slot(evicted_line);
    if (tracked_state[slot] == RESIDENT && tracked_line[slot] == evicted_line) {
      record_outcome(tracked_owner[slot], tracked_generation[slot], false);
      tracked_state[slot] = 0;
    }
  }

  const uint64_t line = addr >> 6;
  const size_t slot = line_slot(line);
  if (prefetch) {
    uint16_t owner = NO_OWNER;
    uint8_t generation = 0;
    if (tracked_state[slot] == PENDING && tracked_line[slot] == line) {
      owner = tracked_owner[slot];
      generation = tracked_generation[slot];
    }
    remember(line, owner, generation, RESIDENT);
  } else if (tracked_state[slot] != 0 && tracked_line[slot] == line) {
    // A demand fill supersedes any stale pending record for this line.
    tracked_state[slot] = 0;
  }
}