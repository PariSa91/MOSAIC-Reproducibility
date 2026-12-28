#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int LINE_ENTRIES = 512;
constexpr int LINE_WAYS = 4;
constexpr int LINE_SETS = LINE_ENTRIES / LINE_WAYS;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 4;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  uint8_t confidence;
  uint8_t degree;
  uint8_t samples;
  uint8_t useful;
  uint8_t valid;
};

// State: 0 = unused, 1 = request outstanding, 2 = prefetched resident,
// 3 = already used.
struct LineEntry {
  uint64_t line;
  uint32_t age;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

PcEntry pc_table[PC_ENTRIES];
LineEntry line_table[LINE_ENTRIES];
uint32_t age_counter;

static_assert(sizeof(pc_table) + sizeof(line_table) <= 32 * 1024,
              "prefetcher metadata exceeds budget");

inline uint64_t mix_line(uint64_t line) {
  line ^= line >> 17;
  line ^= line >> 31;
  line *= 0x9e3779b97f4a7c15ULL;
  return line;
}

inline int line_set(uint64_t line) {
  return static_cast<int>((mix_line(line) >> 56) & (LINE_SETS - 1));
}

inline LineEntry *find_line(uint64_t line) {
  const int base = line_set(line) * LINE_WAYS;
  for (int way = 0; way < LINE_WAYS; ++way) {
    LineEntry &entry = line_table[base + way];
    if (entry.state != 0 && entry.line == line) return &entry;
  }
  return nullptr;
}

inline LineEntry &allocate_line(uint64_t line) {
  const int base = line_set(line) * LINE_WAYS;
  int victim = base;
  uint32_t greatest_age = 0;
  for (int way = 0; way < LINE_WAYS; ++way) {
    const int index = base + way;
    LineEntry &entry = line_table[index];
    if (entry.state == 0) return entry;
    const uint32_t age = age_counter - entry.age;
    if (way == 0 || age > greatest_age) {
      greatest_age = age;
      victim = index;
    }
  }
  return line_table[victim];
}

inline void touch(LineEntry &entry) {
  entry.age = ++age_counter;
}

inline void record_outcome(const LineEntry &tracked, bool useful) {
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

inline bool advance_line(uint64_t line, int32_t stride, int distance,
                         uint64_t &result) {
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
  // Avoid predicting across a physical 4 KiB page boundary.
  return (result >> 6) == (line >> 6);
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(line_table, 0, sizeof(line_table));
  age_counter = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch,
                int type) {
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
    entry.generation = generation;
    entry.confidence = 0;
    entry.degree = 2;
    entry.samples = 0;
    entry.useful = 0;
    entry.valid = 1;
  } else {
    const int64_t delta = static_cast<int64_t>(line) -
                          static_cast<int64_t>(entry.last_line);
    if (delta != 0 && delta >= INT32_MIN && delta <= INT32_MAX) {
      if (delta == entry.stride) {
        if (entry.confidence < 3) ++entry.confidence;
      } else {
        entry.stride = static_cast<int32_t>(delta);
        entry.confidence = 1;
      }

      if (entry.confidence >= 2) {
        for (int distance = 1; distance <= entry.degree; ++distance) {
          uint64_t target;
          if (!advance_line(line, entry.stride, distance, target)) break;
          if (find_line(target) != nullptr) continue;

          if (prefetch_line(target << 6, 1) != 0) {
            LineEntry &tracked = allocate_line(target);
            tracked.line = target;
            tracked.owner = static_cast<uint16_t>(slot);
            tracked.generation = entry.generation;
            tracked.state = 1;
            touch(tracked);
          }
        }
      }
    } else if (delta != 0) {
      entry.stride = 0;
      entry.confidence = 0;
    }
    // Repeated accesses to the same line do not discard a learned stride.
    entry.last_line = line;
  }

  LineEntry *current = find_line(line);
  if (current != nullptr) {
    if (useful_prefetch && current->state != 3) {
      record_outcome(*current, true);
      current->state = 3;
      touch(*current);
    } else if (cache_hit && current->state == 1) {
      // A demand hit arrived before the tracked request filled.
      current->state = 0;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  LineEntry *tracked = find_line(line);
  if (tracked != nullptr) {
    if (prefetch) {
      if (tracked->state == 1) tracked->state = 2;
      touch(*tracked);
    } else if (tracked->state == 1 || tracked->state == 2) {
      // A demand fill superseded the tracked prefetch.
      tracked->state = 0;
    }
  }

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    LineEntry *old = find_line(evicted_line);
    if (old != nullptr) {
      if (old->state == 2) record_outcome(*old, false);
      old->state = 0;
    }
  }
}