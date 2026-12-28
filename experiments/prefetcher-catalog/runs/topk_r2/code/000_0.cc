#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 960;
constexpr int LINE_ENTRIES = 512;
constexpr int MAX_DEGREE = 4;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};

// State: 1 = request accepted, 2 = prefetched line resident, 3 = used.
struct LineEntry {
  uint64_t line;
  uint16_t owner;
  uint8_t state;
};

PcEntry pc_table[PC_ENTRIES];
LineEntry line_table[LINE_ENTRIES];
int degree = 2;
unsigned outcomes = 0;
unsigned useful_outcomes = 0;
unsigned wasted_outcomes = 0;

inline int line_slot(uint64_t line) {
  return static_cast<int>((line ^ (line >> 17) ^ (line >> 31)) % LINE_ENTRIES);
}

inline bool advance_line(uint64_t line, int32_t stride, int distance, uint64_t &result) {
  const int64_t offset = static_cast<int64_t>(stride) * distance;
  if (offset > 0) {
    const uint64_t amount = static_cast<uint64_t>(offset);
    if (line > UINT64_MAX - amount) return false;
    result = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-offset);
    if (line < amount) return false;
    result = line - amount;
  }
  return (result >> 6) == (line >> 6);
}

void record_outcome(bool useful) {
  ++outcomes;
  if (useful) ++useful_outcomes;
  else ++wasted_outcomes;
  if (outcomes >= 64) {
    const unsigned total = useful_outcomes + wasted_outcomes;
    if (total != 0) {
      if (useful_outcomes * 4 >= total * 3 && degree < MAX_DEGREE) ++degree;
      else if (useful_outcomes * 2 < total && degree > 1) --degree;
    }
    outcomes = useful_outcomes = wasted_outcomes = 0;
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(line_table, 0, sizeof(line_table));
  degree = 2;
  outcomes = useful_outcomes = wasted_outcomes = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  const int slot = static_cast<int>(ip % PC_ENTRIES);
  PcEntry &entry = pc_table[slot];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.valid = 1;
  } else {
    const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(entry.last_line);
    if (delta != 0 && delta >= INT32_MIN && delta <= INT32_MAX) {
      if (delta == entry.stride) {
        if (entry.confidence < 3) ++entry.confidence;
      } else {
        entry.stride = static_cast<int32_t>(delta);
        entry.confidence = 1;
      }

      if (entry.confidence >= 2) {
        const int request_degree = entry.confidence >= 3 ? degree : (degree > 1 ? 2 : 1);
        for (int d = 1; d <= request_degree; ++d) {
          uint64_t target;
          if (!advance_line(line, entry.stride, d, target)) break;
          const int target_slot = line_slot(target);
          if (line_table[target_slot].state != 0 && line_table[target_slot].line == target)
            continue;
          if (prefetch_line(target << 6, 1) != 0) {
            line_table[target_slot].line = target;
            line_table[target_slot].owner = static_cast<uint16_t>(slot);
            line_table[target_slot].state = 1;
          }
        }
      }
    } else if (delta == 0) {
      entry.confidence = 0;
      entry.stride = 0;
    } else {
      entry.confidence = 0;
      entry.stride = 0;
    }
    entry.last_line = line;
  }

  if (useful_prefetch) {
    const int tracked_slot = line_slot(line);
    LineEntry &tracked = line_table[tracked_slot];
    if (tracked.state != 0 && tracked.line == line && tracked.state != 3) {
      tracked.state = 3;
      record_outcome(true);
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const int slot = line_slot(line);
  if (prefetch) {
    if (line_table[slot].state != 0 && line_table[slot].line == line)
      line_table[slot].state = 2;
  } else if (line_table[slot].state != 0 && line_table[slot].line == line) {
    // A demand fill arrived before the tracked prefetch became useful.
    line_table[slot].state = 0;
  }

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int evicted_slot = line_slot(evicted_line);
    LineEntry &old = line_table[evicted_slot];
    if (old.state != 0 && old.line == evicted_line) {
      if (old.state == 2) record_outcome(false);
      old.state = 0;
    }
  }
}