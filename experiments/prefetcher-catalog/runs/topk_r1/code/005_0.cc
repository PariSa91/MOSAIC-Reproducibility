#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int PENDING_ENTRIES = 128;
constexpr int MAX_ABS_STRIDE = 1024;
constexpr uint32_t PENDING_TTL = 2048;
constexpr uint16_t NO_OWNER = 0xffff;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  int8_t utility;
  uint8_t confidence;
  uint8_t valid;
};

struct ResidentEntry {
  uint64_t line;
  uint16_t owner_index;
  uint16_t owner_generation;
  uint8_t valid;
  uint8_t prefetched;
  uint8_t used;
};

// owner_index == NO_OWNER means this slot is free.
struct PendingEntry {
  uint64_t line;
  uint32_t age;
  uint16_t owner_index;
  uint16_t owner_generation;
};

PcEntry pc_table[PC_ENTRIES];
ResidentEntry residents[SETS][WAYS];
PendingEntry pending[PENDING_ENTRIES];
uint32_t operate_age;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

int pc_index(uint64_t ip) {
  return static_cast<int>(mix64(ip) % PC_ENTRIES);
}

void adjust_utility(uint16_t index, uint16_t generation, int delta) {
  if (index >= PC_ENTRIES) return;
  PcEntry &e = pc_table[index];
  if (!e.valid || e.generation != generation) return;
  int value = static_cast<int>(e.utility) + delta;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  e.utility = static_cast<int8_t>(value);
}

int prediction_degree(const PcEntry &e) {
  if (e.utility <= -4) return 2;
  if (e.utility >= 4) return 4;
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
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    PendingEntry &p = pending[i];
    if (p.owner_index == NO_OWNER || p.line != line) continue;
    if (static_cast<uint32_t>(operate_age - p.age) <= PENDING_TTL)
      return i;
    p.owner_index = NO_OWNER;
  }
  return -1;
}

void remember_pending(uint64_t line, uint16_t owner_index,
                      uint16_t owner_generation) {
  int slot = -1;
  uint32_t oldest_age = 0;
  uint32_t greatest_elapsed = 0;
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    PendingEntry &p = pending[i];
    if (p.owner_index != NO_OWNER && p.line == line) {
      slot = i;
      break;
    }
    if (p.owner_index == NO_OWNER) {
      slot = i;
      break;
    }
    const uint32_t elapsed = static_cast<uint32_t>(operate_age - p.age);
    if (elapsed > greatest_elapsed) {
      greatest_elapsed = elapsed;
      oldest_age = p.age;
      slot = i;
    }
  }
  (void)oldest_age;
  if (slot < 0) return;
  pending[slot].line = line;
  pending[slot].age = operate_age;
  pending[slot].owner_index = owner_index;
  pending[slot].owner_generation = owner_generation;
}

void penalize_unused(const ResidentEntry &r) {
  if (r.prefetched && !r.used && r.owner_index != NO_OWNER)
    adjust_utility(r.owner_index, r.owner_generation, -1);
}

bool make_target(uint64_t line, int32_t stride, int distance,
                 uint64_t &target) {
  const int64_t delta = static_cast<int64_t>(stride) * distance;
  if (delta >= 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-delta);
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}

void issue_predictions(const PcEntry &e, int owner_index, uint64_t line) {
  const int degree = prediction_degree(e);
  for (int d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!make_target(line, e.stride, d, target)) break;
    if ((target >> 6) != (line >> 6)) break;
    if (target > (UINT64_MAX >> 6)) break;
    if (find_resident(target) >= 0) continue;
    if (find_pending(target) >= 0) continue;

    if (prefetch_line(target << 6, 1) == 0) break;
    remember_pending(target, static_cast<uint16_t>(owner_index), e.generation);
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(residents, 0, sizeof(residents));
  memset(pending, 0, sizeof(pending));
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    pending[i].owner_index = NO_OWNER;
  operate_age = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_age;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    const int way = find_resident(line);
    if (way >= 0) {
      ResidentEntry &r = residents[line % SETS][way];
      if (r.prefetched && !r.used && r.owner_index != NO_OWNER)
        adjust_utility(r.owner_index, r.owner_generation, 2);
      r.used = 1;
    }
  }

  const int pi = pc_index(ip);
  PcEntry &e = pc_table[pi];
  if (!e.valid || e.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    if (generation == 0) generation = 1;
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.generation = generation;
    e.utility = 0;
    e.confidence = 0;
    e.valid = 1;
    return;
  }

  int32_t stride = 0;
  if (line > e.last_line && line - e.last_line <= MAX_ABS_STRIDE)
    stride = static_cast<int32_t>(line - e.last_line);
  else if (line < e.last_line && e.last_line - line <= MAX_ABS_STRIDE)
    stride = -static_cast<int32_t>(e.last_line - line);

  if (stride == 0) {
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
    issue_predictions(e, pi, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;

  ResidentEntry &slot = residents[set][way];
  if (evicted_addr != 0 && slot.valid && slot.line == (evicted_addr >> 6))
    penalize_unused(slot);

  int pending_index = find_pending(line);
  uint16_t owner_index = NO_OWNER;
  uint16_t owner_generation = 0;
  if (prefetch && pending_index >= 0) {
    owner_index = pending[pending_index].owner_index;
    owner_generation = pending[pending_index].owner_generation;
  }
  if (pending_index >= 0)
    pending[pending_index].owner_index = NO_OWNER;

  slot.line = line;
  slot.valid = 1;
  slot.prefetched = prefetch ? 1 : 0;
  slot.used = 0;
  slot.owner_index = owner_index;
  slot.owner_generation = owner_generation;
}