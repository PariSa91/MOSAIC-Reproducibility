#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 256;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int PENDING_SETS = 64;
constexpr int PENDING_WAYS = 4;
constexpr uint32_t PENDING_TTL = 2048;
constexpr uint64_t MAX_STRIDE = 512;
constexpr uint16_t NO_OWNER = 0xffff;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  int8_t utility;
  uint16_t generation;
  uint8_t confidence;
  uint8_t cross_page;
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
  uint32_t age;
  uint16_t owner;
  uint16_t generation;
};

PcEntry pc_table[PC_ENTRIES];
ResidentEntry residents[SETS][WAYS];
PendingEntry pending[PENDING_SETS][PENDING_WAYS];
uint32_t operate_age;

uint64_t hash64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

int pc_index(uint64_t ip) {
  return static_cast<int>(hash64(ip) % PC_ENTRIES);
}

int pending_set(uint64_t line) {
  return static_cast<int>(hash64(line) % PENDING_SETS);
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
  int degree = 2 + static_cast<int>(e.confidence);
  if (degree > 6) degree = 6;
  if (e.utility <= -5 && degree > 2) degree = 2;
  else if (e.utility <= -2 && degree > 3) degree = 3;
  else if (e.utility >= 5 && degree < 6) ++degree;
  return degree;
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
    if (static_cast<uint32_t>(operate_age - p.age) > PENDING_TTL) {
      p.owner = NO_OWNER;
      continue;
    }
    if (p.line == line) return way;
  }
  return -1;
}

void clear_pending(uint64_t line) {
  const int way = find_pending(line);
  if (way >= 0) pending[pending_set(line)][way].owner = NO_OWNER;
}

void remember_pending(uint64_t line, uint16_t owner, uint16_t generation) {
  const int set = pending_set(line);
  int slot = -1;
  uint32_t oldest = 0;
  for (int way = 0; way < PENDING_WAYS; ++way) {
    PendingEntry &p = pending[set][way];
    const uint32_t age = static_cast<uint32_t>(operate_age - p.age);
    if (p.owner == NO_OWNER || age > PENDING_TTL) {
      slot = way;
      break;
    }
    if (slot < 0 || age > oldest) {
      slot = way;
      oldest = age;
    }
  }
  PendingEntry &p = pending[set][slot];
  p.line = line;
  p.age = operate_age;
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
  const int degree = prediction_degree(e);
  const uint64_t start_page = line >> 6;
  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t target;
    if (!make_target(line, e.stride, distance, target)) break;
    const uint64_t target_page = target >> 6;
    if (target_page != start_page) {
      const uint64_t page_distance = target_page > start_page
          ? target_page - start_page : start_page - target_page;
      if (e.cross_page == 0 || page_distance > 1) break;
    }
    if (find_resident(target) >= 0 || find_pending(target) >= 0) continue;

    int fill_l1 = (distance == 1 || e.utility >= 3) ? 1 : 0;
    if (e.utility <= -4) fill_l1 = 0;
    if (prefetch_line(target << 6, fill_l1) == 0) break;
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
      if (r.prefetched && !r.used) {
        if (r.owner != NO_OWNER) adjust_utility(r.owner, r.generation, 2);
        r.used = 1;
      }
    }
  }
  clear_pending(line);

  const int index = pc_index(ip);
  PcEntry &e = pc_table[index];
  if (!e.valid || e.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    if (generation == 0) generation = 1;
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.generation = generation;
    e.confidence = 0;
    e.cross_page = 0;
    e.valid = 1;
    return;
  }

  const uint64_t previous_line = e.last_line;
  int64_t stride = 0;
  bool out_of_range = false;
  if (line >= previous_line) {
    const uint64_t diff = line - previous_line;
    if (diff <= MAX_STRIDE) stride = static_cast<int64_t>(diff);
    else out_of_range = true;
  } else {
    const uint64_t diff = previous_line - line;
    if (diff <= MAX_STRIDE) stride = -static_cast<int64_t>(diff);
    else out_of_range = true;
  }

  if (out_of_range) {
    e.stride = 0;
    e.confidence = 0;
    e.cross_page = 0;
  } else if (stride != 0) {
    if (stride == e.stride) {
      if (e.confidence < 4) ++e.confidence;
      if ((previous_line >> 6) != (line >> 6) && e.cross_page < 2)
        ++e.cross_page;
    } else {
      e.stride = stride;
      e.confidence = 0;
      e.cross_page = 0;
    }
  }
  e.last_line = line;

  // Two consecutive observations of the same nonzero stride are required.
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