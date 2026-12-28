#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 256;
constexpr int TRACK_SETS = 256;
constexpr int TRACK_WAYS = 3;
constexpr int TRACK_ENTRIES = TRACK_SETS * TRACK_WAYS;
constexpr int L1_SETS = 64;
constexpr int L1_WAYS = 12;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 8;
constexpr uint64_t INVALID_LINE = ~uint64_t{0};

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int32_t alternate_stride;
  int32_t last_delta;
  int32_t previous_delta;
  uint16_t generation;
  uint8_t confidence;
  uint8_t degree;
  uint8_t outcomes;
  uint8_t useful;
  uint8_t late;
  uint8_t mode;  // 1 = constant stride, 2 = alternating stride
  uint8_t valid;
};

// State: 0 = empty, 1 = request outstanding, 2 = prefetched resident,
// 3 = demand already satisfied, 4 = demand arrived before prefetch fill.
struct LineEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

PcEntry pc_table[PC_ENTRIES];
LineEntry line_table[TRACK_ENTRIES];
uint8_t replace_way[TRACK_SETS];
uint64_t l1_lines[L1_SETS * L1_WAYS];

static_assert(sizeof(pc_table) + sizeof(line_table) + sizeof(replace_way) +
                  sizeof(l1_lines) <= 32 * 1024,
              "prefetcher metadata exceeds budget");

inline uint64_t mix_line(uint64_t line) {
  line ^= line >> 17;
  line ^= line >> 31;
  line *= 0x9e3779b97f4a7c15ULL;
  return line;
}

inline int tracking_set(uint64_t line) {
  return static_cast<int>((mix_line(line) >> 56) & (TRACK_SETS - 1));
}

inline LineEntry *find_line(uint64_t line) {
  const int base = tracking_set(line) * TRACK_WAYS;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    LineEntry &entry = line_table[base + way];
    if (entry.state != 0 && entry.line == line) return &entry;
  }
  return nullptr;
}

inline bool l1_contains(uint64_t line) {
  const int base = static_cast<int>(line & (L1_SETS - 1)) * L1_WAYS;
  for (int way = 0; way < L1_WAYS; ++way) {
    if (l1_lines[base + way] == line) return true;
  }
  return false;
}

inline void record_outcome(const LineEntry &tracked, bool was_useful) {
  if (tracked.owner >= PC_ENTRIES) return;
  PcEntry &owner = pc_table[tracked.owner];
  if (!owner.valid || owner.generation != tracked.generation) return;

  if (owner.outcomes < 255) ++owner.outcomes;
  if (was_useful && owner.useful < 255) ++owner.useful;
  if (owner.outcomes >= 12) {
    if (owner.useful >= 9 && owner.degree < MAX_DEGREE) {
      ++owner.degree;
    } else if (owner.useful <= 3 && owner.degree > MIN_DEGREE) {
      --owner.degree;
    }
    owner.outcomes = 0;
    owner.useful = 0;
  }
}

inline void record_late(LineEntry &tracked) {
  if (tracked.owner < PC_ENTRIES) {
    PcEntry &owner = pc_table[tracked.owner];
    if (owner.valid && owner.generation == tracked.generation) {
      if (owner.late < 255) ++owner.late;
      if (owner.late >= 3) {
        if (owner.degree < MAX_DEGREE) ++owner.degree;
        owner.late = 0;
      }
    }
  }
  tracked.state = 4;
}

inline void retire_line(uint64_t line) {
  LineEntry *tracked = find_line(line);
  if (tracked == nullptr) return;
  if (tracked->state == 2) record_outcome(*tracked, false);
  tracked->state = 0;
}

inline LineEntry &allocate_line(uint64_t line) {
  const int set = tracking_set(line);
  const int base = set * TRACK_WAYS;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    LineEntry &entry = line_table[base + way];
    if (entry.state == 0) return entry;
  }

  int victim_way = -1;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    const uint8_t state = line_table[base + way].state;
    if (state == 3 || state == 4) {
      victim_way = way;
      break;
    }
  }
  if (victim_way < 0) {
    victim_way = replace_way[set] % TRACK_WAYS;
    replace_way[set] = static_cast<uint8_t>((victim_way + 1) % TRACK_WAYS);
  }
  return line_table[base + victim_way];
}

inline bool get_stride(uint64_t current, uint64_t previous, int32_t &delta) {
  if (current > previous) {
    const uint64_t distance = current - previous;
    if (distance > 2147483647ULL) return false;
    delta = static_cast<int32_t>(distance);
    return true;
  }
  const uint64_t distance = previous - current;
  if (distance > 2147483648ULL) return false;
  if (distance == 2147483648ULL) {
    delta = (-2147483647 - 1);
  } else {
    delta = -static_cast<int32_t>(distance);
  }
  return true;
}

inline bool advance_line(uint64_t line, int32_t stride, uint64_t &result) {
  if (stride > 0) {
    const uint64_t amount = static_cast<uint32_t>(stride);
    if (line > UINT64_MAX - amount) return false;
    result = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(stride));
    if (line < amount) return false;
    result = line - amount;
  }
  return (result >> 6) == (line >> 6);
}

inline void train_stride(PcEntry &entry, int32_t delta) {
  if (entry.mode == 2) {
    const int32_t expected = (entry.last_delta == entry.stride)
                                 ? entry.alternate_stride
                                 : entry.stride;
    if (delta == expected) {
      if (entry.confidence < 3) ++entry.confidence;
    } else {
      entry.mode = 1;
      entry.stride = delta;
      entry.alternate_stride = 0;
      entry.confidence = 1;
    }
  } else if (entry.confidence == 0) {
    entry.mode = 1;
    entry.stride = delta;
    entry.confidence = 1;
  } else if (delta == entry.stride) {
    if (entry.confidence < 3) ++entry.confidence;
  } else if (delta == entry.previous_delta && delta != entry.last_delta) {
    // The observed deltas form A, B, A; predict B next, then alternate.
    entry.mode = 2;
    entry.stride = delta;
    entry.alternate_stride = entry.last_delta;
    entry.confidence = 2;
  } else {
    entry.mode = 1;
    entry.stride = delta;
    entry.alternate_stride = 0;
    entry.confidence = 1;
  }
  entry.previous_delta = entry.last_delta;
  entry.last_delta = delta;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(line_table, 0, sizeof(line_table));
  memset(replace_way, 0, sizeof(replace_way));
  for (int i = 0; i < L1_SETS * L1_WAYS; ++i) l1_lines[i] = INVALID_LINE;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;

  LineEntry *current = find_line(line);
  if (current != nullptr) {
    if (useful_prefetch && current->state != 3) {
      record_outcome(*current, true);
      current->state = 3;
    } else if (current->state == 1 && cache_hit) {
      current->state = 4;
    } else if (current->state == 1 && !cache_hit) {
      record_late(*current);
    }
  }

  const int slot = static_cast<int>(ip % PC_ENTRIES);
  PcEntry &entry = pc_table[slot];
  if (!entry.valid || entry.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(entry.generation + 1);
    if (generation == 0) generation = 1;
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.alternate_stride = 0;
    entry.last_delta = 0;
    entry.previous_delta = 0;
    entry.generation = generation;
    entry.confidence = 0;
    entry.degree = 2;
    entry.outcomes = 0;
    entry.useful = 0;
    entry.late = 0;
    entry.mode = 1;
    entry.valid = 1;
    return;
  }

  int32_t delta = 0;
  const bool representable = get_stride(line, entry.last_line, delta);
  if (representable && delta != 0) {
    train_stride(entry, delta);

    if (entry.confidence >= 2) {
      uint64_t target = line;
      for (int distance = 1; distance <= entry.degree; ++distance) {
        int32_t prediction = entry.stride;
        if (entry.mode == 2) {
          prediction = ((distance & 1) != 0)
                           ? ((entry.last_delta == entry.stride)
                                  ? entry.alternate_stride : entry.stride)
                           : ((entry.last_delta == entry.stride)
                                  ? entry.stride : entry.alternate_stride);
        }
        uint64_t next;
        if (!advance_line(target, prediction, next)) break;
        target = next;
        if (l1_contains(target) || find_line(target) != nullptr) continue;
        if (prefetch_line(target << 6, 1) == 0) break;

        LineEntry &tracked = allocate_line(target);
        tracked.line = target;
        tracked.owner = static_cast<uint16_t>(slot);
        tracked.generation = entry.generation;
        tracked.state = 1;
      }
    }
  } else if (!representable) {
    entry.stride = 0;
    entry.alternate_stride = 0;
    entry.confidence = 0;
    entry.mode = 1;
    entry.last_delta = 0;
    entry.previous_delta = 0;
  }
  entry.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= L1_SETS || way < 0 || way >= L1_WAYS) return;

  const int index = set * L1_WAYS + way;
  if (l1_lines[index] != INVALID_LINE && l1_lines[index] != line) {
    retire_line(l1_lines[index]);
  } else if (l1_lines[index] == INVALID_LINE && evicted_addr != 0) {
    retire_line(evicted_addr >> 6);
  }
  l1_lines[index] = line;

  LineEntry *tracked = find_line(line);
  if (tracked == nullptr) return;
  if (prefetch) {
    if (tracked->state == 1) tracked->state = 2;
    else if (tracked->state == 4) tracked->state = 3;
  } else {
    tracked->state = 0;
  }
}