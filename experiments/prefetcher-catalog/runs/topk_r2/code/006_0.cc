#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 384;
constexpr int LINE_SETS = 512;
constexpr int LINE_WAYS = 2;
constexpr int LINE_ENTRIES = LINE_SETS * LINE_WAYS;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 6;

// State: 0 = empty, 1 = request outstanding, 2 = prefetched resident,
// 3 = demand used, 4 = demand arrived before the request completed.
struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  uint8_t confidence;
  uint8_t degree;
  uint8_t samples;
  uint8_t useful;
  uint8_t late;
  uint8_t valid;
};

struct LineEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

PcEntry pc_table[PC_ENTRIES];
LineEntry line_table[LINE_ENTRIES];
uint8_t replace_way[LINE_SETS];

static_assert(sizeof(pc_table) + sizeof(line_table) + sizeof(replace_way) <=
                  32 * 1024,
              "prefetcher metadata exceeds budget");

inline uint64_t mix_line(uint64_t line) {
  line ^= line >> 17;
  line ^= line >> 31;
  line *= 0x9e3779b97f4a7c15ULL;
  return line;
}

inline int line_set(uint64_t line) {
  return static_cast<int>((mix_line(line) >> 55) & (LINE_SETS - 1));
}

inline LineEntry *find_line(uint64_t line) {
  const int base = line_set(line) * LINE_WAYS;
  for (int way = 0; way < LINE_WAYS; ++way) {
    LineEntry &entry = line_table[base + way];
    if (entry.state != 0 && entry.line == line) return &entry;
  }
  return nullptr;
}

inline void record_outcome(const LineEntry &tracked, bool was_useful) {
  if (tracked.owner >= PC_ENTRIES) return;
  PcEntry &owner = pc_table[tracked.owner];
  if (!owner.valid || owner.generation != tracked.generation) return;

  if (owner.samples < 255) ++owner.samples;
  if (was_useful && owner.useful < 255) ++owner.useful;
  if (owner.samples >= 16) {
    if (owner.useful >= 12 && owner.degree < MAX_DEGREE) {
      ++owner.degree;
    } else if (owner.useful <= 6 && owner.degree > MIN_DEGREE) {
      --owner.degree;
    }
    owner.samples = 0;
    owner.useful = 0;
  }
}

inline void record_late(LineEntry &tracked) {
  if (tracked.owner < PC_ENTRIES) {
    PcEntry &owner = pc_table[tracked.owner];
    if (owner.valid && owner.generation == tracked.generation) {
      if (owner.late < 255) ++owner.late;
      if (owner.late >= 2) {
        if (owner.degree < MAX_DEGREE) ++owner.degree;
        owner.late = 0;
      }
    }
  }
  tracked.state = 4;
}

inline LineEntry &allocate_line(uint64_t line) {
  const int set = line_set(line);
  const int base = set * LINE_WAYS;
  for (int way = 0; way < LINE_WAYS; ++way) {
    LineEntry &entry = line_table[base + way];
    if (entry.state == 0) return entry;
  }

  const int victim_way = replace_way[set] & 1;
  replace_way[set] = static_cast<uint8_t>(victim_way ^ 1);
  LineEntry &victim = line_table[base + victim_way];
  if (victim.state == 2) record_outcome(victim, false);
  victim.state = 0;
  return victim;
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
  // Avoid assuming that physically adjacent pages are contiguous.
  return (result >> 6) == (line >> 6);
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(line_table, 0, sizeof(line_table));
  memset(replace_way, 0, sizeof(replace_way));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;

  // Apply demand feedback before generating predictions.
  LineEntry *current = find_line(line);
  if (current != nullptr) {
    if (useful_prefetch && current->state != 3) {
      record_outcome(*current, true);
      current->state = 3;
    } else if (current->state == 1 && cache_hit) {
      // A demand hit makes the outstanding request redundant.
      current->state = 0;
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
    entry.generation = generation;
    entry.confidence = 0;
    entry.degree = 2;
    entry.samples = 0;
    entry.useful = 0;
    entry.late = 0;
    entry.valid = 1;
    return;
  }

  int32_t delta = 0;
  const bool representable = get_stride(line, entry.last_line, delta);
  if (representable && delta != 0) {
    if (delta == entry.stride) {
      if (entry.confidence < 3) ++entry.confidence;
    } else {
      entry.stride = delta;
      entry.confidence = 1;
    }

    if (entry.confidence >= 2) {
      for (int distance = 1; distance <= entry.degree; ++distance) {
        uint64_t target;
        if (!advance_line(line, entry.stride, distance, target)) break;
        if (find_line(target) != nullptr) continue;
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
    entry.confidence = 0;
  }

  // A repeated access does not erase an established stride.
  entry.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    LineEntry *old = find_line(evicted_line);
    if (old != nullptr) {
      if (old->state == 2) record_outcome(*old, false);
      old->state = 0;
    }
  }

  LineEntry *tracked = find_line(line);
  if (tracked == nullptr) return;
  if (prefetch) {
    if (tracked->state == 1 || tracked->state == 4) tracked->state = 2;
  } else if (tracked->state == 1 || tracked->state == 2 ||
             tracked->state == 4) {
    // A demand fill superseded the tracked request.
    tracked->state = 0;
  }
}