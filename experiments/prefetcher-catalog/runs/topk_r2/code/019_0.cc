#include "pf_api.h"

namespace {
constexpr int PC_SETS = 128;
constexpr int PC_WAYS = 2;
constexpr int PC_ENTRIES = PC_SETS * PC_WAYS;
constexpr int TRACK_SETS = 256;
constexpr int TRACK_WAYS = 4;
constexpr int L1_SETS = 64;
constexpr int L1_WAYS = 12;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 8;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  uint8_t confidence;
  uint8_t degree;
  uint8_t outcomes;
  uint8_t useful;
  uint8_t late;
  uint8_t valid;
};

// 0 = empty, 1 = request outstanding, 2 = prefetched resident,
// 3 = demand-used, 4 = demand raced the prefetch.
struct LineEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

PcEntry pc_table[PC_ENTRIES];
uint8_t pc_replace[PC_SETS];
LineEntry line_table[TRACK_SETS * TRACK_WAYS];
uint8_t track_replace[TRACK_SETS];
uint64_t l1_lines[L1_SETS * L1_WAYS];
uint8_t l1_valid[L1_SETS * L1_WAYS];

static_assert(sizeof(pc_table) + sizeof(pc_replace) + sizeof(line_table) +
                  sizeof(track_replace) + sizeof(l1_lines) + sizeof(l1_valid) <=
                  32 * 1024,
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

inline int find_pc(uint64_t ip) {
  const int base = static_cast<int>(ip % PC_SETS) * PC_WAYS;
  for (int way = 0; way < PC_WAYS; ++way) {
    const int index = base + way;
    if (pc_table[index].valid && pc_table[index].tag == ip) return index;
  }
  return -1;
}

inline int allocate_pc(uint64_t ip) {
  const int set = static_cast<int>(ip % PC_SETS);
  const int base = set * PC_WAYS;
  for (int way = 0; way < PC_WAYS; ++way) {
    if (!pc_table[base + way].valid) return base + way;
  }
  const int way = pc_replace[set] % PC_WAYS;
  pc_replace[set] = static_cast<uint8_t>((way + 1) % PC_WAYS);
  return base + way;
}

inline LineEntry *find_line(uint64_t line) {
  const int base = tracking_set(line) * TRACK_WAYS;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    LineEntry &entry = line_table[base + way];
    if (entry.state != 0 && entry.line == line) return &entry;
  }
  return nullptr;
}

inline LineEntry &allocate_line(uint64_t line) {
  const int set = tracking_set(line);
  const int base = set * TRACK_WAYS;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    if (line_table[base + way].state == 0) return line_table[base + way];
  }
  // Retain live requests and prefetched residents when possible.
  for (int state : {3, 4}) {
    for (int way = 0; way < TRACK_WAYS; ++way) {
      if (line_table[base + way].state == state) return line_table[base + way];
    }
  }
  const int way = track_replace[set] % TRACK_WAYS;
  track_replace[set] = static_cast<uint8_t>((way + 1) % TRACK_WAYS);
  (void)line;
  return line_table[base + way];
}

inline bool l1_contains(uint64_t line) {
  const int base = static_cast<int>(line & (L1_SETS - 1)) * L1_WAYS;
  for (int way = 0; way < L1_WAYS; ++way) {
    const int index = base + way;
    if (l1_valid[index] && l1_lines[index] == line) return true;
  }
  return false;
}

inline void record_outcome(const LineEntry &tracked, bool was_useful) {
  if (tracked.owner >= PC_ENTRIES) return;
  PcEntry &owner = pc_table[tracked.owner];
  if (!owner.valid || owner.generation != tracked.generation) return;

  if (owner.outcomes < 255) ++owner.outcomes;
  if (was_useful && owner.useful < 255) ++owner.useful;
  // Use batches so a short-lived PC does not change degree on one sample.
  if (owner.outcomes >= 12) {
    if (owner.useful * 4 >= owner.outcomes * 3 && owner.degree < MAX_DEGREE) {
      ++owner.degree;
    } else if (owner.useful * 5 <= owner.outcomes * 2 &&
               owner.degree > MIN_DEGREE) {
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
      if (owner.late >= 2) {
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

inline bool get_stride(uint64_t current, uint64_t previous, int32_t &delta) {
  if (current > previous) {
    const uint64_t distance = current - previous;
    if (distance > 2147483647ULL) return false;
    delta = static_cast<int32_t>(distance);
    return true;
  }
  const uint64_t distance = previous - current;
  if (distance > 2147483648ULL) return false;
  if (distance == 2147483648ULL) delta = (-2147483647 - 1);
  else delta = -static_cast<int32_t>(distance);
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
  // Physical pages need not be adjacent; do not cross a 4 KiB boundary.
  return (result >> 6) == (line >> 6) && result <= (UINT64_MAX >> 6);
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(pc_replace, 0, sizeof(pc_replace));
  memset(line_table, 0, sizeof(line_table));
  memset(track_replace, 0, sizeof(track_replace));
  memset(l1_lines, 0, sizeof(l1_lines));
  memset(l1_valid, 0, sizeof(l1_valid));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;

  // Consume demand feedback before issuing predictions for this access.
  LineEntry *current = find_line(line);
  if (current != nullptr) {
    if (useful_prefetch && current->state != 3) {
      record_outcome(*current, true);
      current->state = 3;
    } else if (current->state == 1 && cache_hit) {
      current->state = 0;
    } else if (current->state == 1 && !cache_hit) {
      record_late(*current);
    }
  }

  int slot = find_pc(ip);
  if (slot < 0) {
    slot = allocate_pc(ip);
    PcEntry &entry = pc_table[slot];
    uint16_t generation = static_cast<uint16_t>(entry.generation + 1);
    if (generation == 0) generation = 1;
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.generation = generation;
    entry.confidence = 0;
    entry.degree = 2;
    entry.outcomes = 0;
    entry.useful = 0;
    entry.late = 0;
    entry.valid = 1;
    return;
  }

  PcEntry &entry = pc_table[slot];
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
    entry.confidence = 0;
  }
  // Repeated accesses to one line do not erase a learned nonzero stride.
  entry.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= L1_SETS || way < 0 || way >= L1_WAYS) return;

  const int index = set * L1_WAYS + way;
  if (l1_valid[index] && l1_lines[index] != line) {
    retire_line(l1_lines[index]);
  }
  if (evicted_addr != 0 &&
      (!l1_valid[index] || l1_lines[index] != (evicted_addr >> 6))) {
    retire_line(evicted_addr >> 6);
  }
  l1_lines[index] = line;
  l1_valid[index] = 1;

  LineEntry *tracked = find_line(line);
  if (tracked == nullptr) return;
  if (prefetch) {
    if (tracked->state == 1) tracked->state = 2;
    else if (tracked->state == 4) tracked->state = 0;
  } else if (tracked->state == 1 || tracked->state == 2 ||
             tracked->state == 4) {
    tracked->state = 0;
  }
}