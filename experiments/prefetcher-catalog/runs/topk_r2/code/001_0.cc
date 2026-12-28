#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int LINE_ENTRIES = 1024;
constexpr int MAX_DEGREE = 4;
constexpr int MIN_DEGREE = 1;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t degree;
  uint8_t samples;
  uint8_t useful;
  uint8_t valid;
  uint16_t generation;
};

// State: 1 = request accepted, 2 = prefetched line resident, 3 = used.
struct LineEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

PcEntry pc_table[PC_ENTRIES];
LineEntry line_table[LINE_ENTRIES];

inline int line_slot(uint64_t line) {
  uint64_t x = line;
  x ^= x >> 17;
  x ^= x >> 31;
  x *= 0x9e3779b97f4a7c15ULL;
  return static_cast<int>((x >> 54) & (LINE_ENTRIES - 1));
}

inline bool advance_line(uint64_t line, int32_t stride, int distance, uint64_t &result) {
  const int64_t offset = static_cast<int64_t>(stride) * distance;
  if (offset >= 0) {
    const uint64_t amount = static_cast<uint64_t>(offset);
    if (line > UINT64_MAX - amount) return false;
    result = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-offset);
    if (line < amount) return false;
    result = line - amount;
  }
  // Stay within the same 4 KiB physical page.
  return (result >> 6) == (line >> 6);
}

void record_outcome(const LineEntry &tracked, bool useful) {
  if (tracked.owner >= PC_ENTRIES) return;
  PcEntry &owner = pc_table[tracked.owner];
  if (!owner.valid || owner.generation != tracked.generation) return;

  ++owner.samples;
  if (useful) ++owner.useful;
  if (owner.samples >= 16) {
    if (owner.useful >= 12 && owner.degree < MAX_DEGREE) {
      ++owner.degree;
    } else if (owner.useful < 8 && owner.degree > MIN_DEGREE) {
      --owner.degree;
    }
    owner.samples = 0;
    owner.useful = 0;
  }
}

inline void clear_line(LineEntry &entry) {
  entry.state = 0;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(line_table, 0, sizeof(line_table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  const int slot = static_cast<int>(ip % PC_ENTRIES);
  PcEntry &entry = pc_table[slot];

  if (!entry.valid || entry.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(entry.generation + 1);
    if (generation == 0) generation = 1;
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.degree = 2;
    entry.samples = 0;
    entry.useful = 0;
    entry.valid = 1;
    entry.generation = generation;
  } else {
    const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(entry.last_line);
    if (delta != 0 && delta >= -2147483648LL && delta <= 2147483647LL) {
      if (delta == entry.stride) {
        if (entry.confidence < 3) ++entry.confidence;
      } else {
        entry.stride = static_cast<int32_t>(delta);
        entry.confidence = 1;
      }

      if (entry.confidence >= 2) {
        for (int d = 1; d <= entry.degree; ++d) {
          uint64_t target;
          if (!advance_line(line, entry.stride, d, target)) break;

          const int target_slot = line_slot(target);
          LineEntry &tracked = line_table[target_slot];
          if (tracked.state != 0 && tracked.line == target) continue;

          if (prefetch_line(target << 6, 1) != 0) {
            tracked.line = target;
            tracked.owner = static_cast<uint16_t>(slot);
            tracked.generation = entry.generation;
            tracked.state = 1;
          }
        }
      }
    }
    // A repeated access to the same line does not invalidate a learned stride.
    entry.last_line = line;
  }

  const int current_slot = line_slot(line);
  LineEntry &current = line_table[current_slot];
  if (useful_prefetch && current.state != 0 && current.line == line && current.state != 3) {
    record_outcome(current, true);
    current.state = 3;
  } else if (cache_hit && current.state == 1 && current.line == line) {
    // The demand hit beat the outstanding prefetch, so it was not useful.
    clear_line(current);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const int slot = line_slot(line);
  LineEntry &tracked = line_table[slot];

  if (tracked.state != 0 && tracked.line == line) {
    if (prefetch) {
      if (tracked.state == 1) tracked.state = 2;
    } else if (tracked.state == 1) {
      // A demand fill arrived before the tracked prefetch could be used.
      clear_line(tracked);
    }
  }

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    LineEntry &old = line_table[line_slot(evicted_line)];
    if (old.state != 0 && old.line == evicted_line) {
      if (old.state == 2) record_outcome(old, false);
      clear_line(old);
    }
  }
}