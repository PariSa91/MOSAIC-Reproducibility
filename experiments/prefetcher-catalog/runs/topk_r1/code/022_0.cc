#include "pf_api.h"

namespace {
constexpr int PC_SETS = 256;
constexpr int PC_WAYS = 2;
constexpr int PC_ENTRIES = PC_SETS * PC_WAYS;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int PENDING_SETS = 128;
constexpr int PENDING_WAYS = 8;
constexpr uint64_t PENDING_TTL = 2048;
constexpr uint64_t MAX_STRIDE = 256;
constexpr uint16_t NO_OWNER = 0xffff;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  uint64_t stamp;
  int64_t stride;
  int8_t utility;
  uint16_t generation;
  uint8_t confidence;
  uint8_t valid;
};

struct ResidentEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t valid;
  uint8_t prefetched;
  uint8_t used;
};

struct PendingEntry {
  uint64_t line;
  uint64_t age;
  uint16_t owner;
  uint16_t generation;
};

PcEntry pc_table[PC_SETS][PC_WAYS];
ResidentEntry residents[SETS][WAYS];
PendingEntry pending[PENDING_SETS][PENDING_WAYS];
uint64_t clock_tick;

uint64_t hash64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

int pc_set(uint64_t ip) {
  return static_cast<int>(hash64(ip) % PC_SETS);
}

int pending_set(uint64_t line) {
  return static_cast<int>(hash64(line) % PENDING_SETS);
}

int lookup_pc(uint64_t ip) {
  const int set = pc_set(ip);
  for (int way = 0; way < PC_WAYS; ++way) {
    PcEntry &e = pc_table[set][way];
    if (e.valid && e.tag == ip) {
      e.stamp = ++clock_tick;
      return set * PC_WAYS + way;
    }
  }

  int victim = 0;
  if (pc_table[set][0].valid &&
      (!pc_table[set][1].valid ||
       pc_table[set][1].stamp < pc_table[set][0].stamp))
    victim = 1;

  PcEntry &e = pc_table[set][victim];
  uint16_t generation = static_cast<uint16_t>(e.generation + 1);
  if (generation == 0) generation = 1;
  e.tag = ip;
  e.last_line = 0;
  e.stamp = ++clock_tick;
  e.stride = 0;
  e.utility = 0;
  e.generation = generation;
  e.confidence = 0;
  e.valid = 1;
  return set * PC_WAYS + victim;
}

PcEntry &entry_by_index(int index) {
  return pc_table[index / PC_WAYS][index % PC_WAYS];
}

void adjust_utility(uint16_t index, uint16_t generation, int delta) {
  if (index >= PC_ENTRIES) return;
  PcEntry &e = entry_by_index(index);
  if (!e.valid || e.generation != generation) return;
  int value = static_cast<int>(e.utility) + delta;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  e.utility = static_cast<int8_t>(value);
}

int degree_for(const PcEntry &e) {
  if (e.utility <= -5) return 1;
  if (e.utility <= -2) return 2;
  if (e.utility >= 6) return 5;
  if (e.utility >= 3) return 4;
  return 3;
}

int find_resident(uint64_t line) {
  const int set = static_cast<int>(line % SETS);
  for (int way = 0; way < WAYS; ++way)
    if (residents[set][way].valid && residents[set][way].line == line)
      return way;
  return -1;
}

int find_pending(uint64_t line) {
  const int set = pending_set(line);
  for (int way = 0; way < PENDING_WAYS; ++way) {
    PendingEntry &p = pending[set][way];
    if (p.owner == NO_OWNER) continue;
    if (clock_tick - p.age > PENDING_TTL) {
      p.owner = NO_OWNER;
      continue;
    }
    if (p.line == line) return way;
  }
  return -1;
}

int take_pending(uint64_t line) {
  const int way = find_pending(line);
  if (way >= 0) pending[pending_set(line)][way].owner = NO_OWNER;
  return way;
}

void remember_pending(uint64_t line, uint16_t owner, uint16_t generation) {
  const int set = pending_set(line);
  int slot = 0;
  uint64_t oldest_age = 0;
  bool found_free = false;

  for (int way = 0; way < PENDING_WAYS; ++way) {
    PendingEntry &p = pending[set][way];
    if (p.owner == NO_OWNER || clock_tick - p.age > PENDING_TTL) {
      slot = way;
      found_free = true;
      break;
    }
    const uint64_t age = clock_tick - p.age;
    if (age >= oldest_age) {
      oldest_age = age;
      slot = way;
    }
  }

  (void)found_free;
  PendingEntry &p = pending[set][slot];
  p.line = line;
  p.age = clock_tick;
  p.owner = owner;
  p.generation = generation;
}

bool make_target(uint64_t line, int64_t stride, int distance,
                 uint64_t &target) {
  const int64_t delta = stride * static_cast<int64_t>(distance);
  if (delta > 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-delta);
    if (line < amount) return false;
    target = line - amount;
  }
  return target <= (UINT64_MAX >> 6);
}

void issue_predictions(const PcEntry &e, int owner, uint64_t line) {
  const int degree = degree_for(e);
  const int l1_depth = (e.utility >= 4) ? 2 : 1;

  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t target;
    if (!make_target(line, e.stride, distance, target)) break;
    if ((target >> 6) != (line >> 6)) break;
    if (find_resident(target) >= 0 || find_pending(target) >= 0) continue;

    if (prefetch_line(target << 6, distance <= l1_depth ? 1 : 0) == 0)
      break;
    remember_pending(target, static_cast<uint16_t>(owner), e.generation);
  }
}

void penalize_unused(const ResidentEntry &r) {
  if (r.prefetched && !r.used && r.owner != NO_OWNER)
    adjust_utility(r.owner, r.generation, -1);
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(residents, 0, sizeof(residents));
  memset(pending, 0, sizeof(pending));
  for (int set = 0; set < PENDING_SETS; ++set)
    for (int way = 0; way < PENDING_WAYS; ++way)
      pending[set][way].owner = NO_OWNER;
  clock_tick = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++clock_tick;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    const int way = find_resident(line);
    if (way >= 0) {
      ResidentEntry &r = residents[line % SETS][way];
      if (r.prefetched && !r.used) {
        if (r.owner != NO_OWNER) adjust_utility(r.owner, r.generation, 2);
        r.used = 1;
      }
    }
  }

  const int pending_way = find_pending(line);
  if (pending_way >= 0) {
    PendingEntry &p = pending[pending_set(line)][pending_way];
    if (!cache_hit) adjust_utility(p.owner, p.generation, -1);
    p.owner = NO_OWNER;
  }

  const int index = lookup_pc(ip);
  PcEntry &e = entry_by_index(index);
  if (e.last_line == 0 && e.stride == 0 && e.confidence == 0) {
    // A valid PC entry can legitimately begin at line zero; the tag lookup
    // is initialized explicitly on first observation below via this flag.
  }

  // Newly allocated entries have no prior sample. Use a separate sentinel
  // state encoded by confidence 255, which is not used by the predictor.
  if (e.confidence == 255) {
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    return;
  }

  int64_t stride = 0;
  bool out_of_range = false;
  if (line >= e.last_line) {
    const uint64_t diff = line - e.last_line;
    if (diff <= MAX_STRIDE) stride = static_cast<int64_t>(diff);
    else out_of_range = true;
  } else {
    const uint64_t diff = e.last_line - line;
    if (diff <= MAX_STRIDE) stride = -static_cast<int64_t>(diff);
    else out_of_range = true;
  }

  if (out_of_range || stride == 0) {
    e.stride = 0;
    e.confidence = 0;
  } else if (stride == e.stride) {
    if (e.confidence < 3) ++e.confidence;
  } else {
    e.stride = stride;
    e.confidence = 0;
  }
  e.last_line = line;

  if (e.confidence >= 1 && e.stride != 0)
    issue_predictions(e, index, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)evicted_addr;
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;

  const uint64_t line = addr >> 6;
  ResidentEntry &slot = residents[set][way];
  if (slot.valid && slot.line != line) penalize_unused(slot);

  uint16_t owner = NO_OWNER;
  uint16_t generation = 0;
  const int pending_way = find_pending(line);
  if (pending_way >= 0) {
    PendingEntry &p = pending[pending_set(line)][pending_way];
    if (prefetch) {
      owner = p.owner;
      generation = p.generation;
    }
    p.owner = NO_OWNER;
  }

  slot.line = line;
  slot.owner = owner;
  slot.generation = generation;
  slot.valid = 1;
  slot.prefetched = prefetch ? 1 : 0;
  slot.used = 0;
}