#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 2048;
constexpr int TRACK_SETS = 4096;
constexpr int TRACK_WAYS = 2;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 5;
constexpr uint64_t PENDING_LIFETIME = 512;

enum : uint8_t { EMPTY = 0, PENDING = 1, RESIDENT_PREFETCH = 2 };

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint16_t outcomes;
  uint16_t useful;
  uint8_t confidence;
  uint8_t degree;
  bool valid;
};

struct LineEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint64_t age;
  uint8_t state;
};

PcEntry pc_table[PC_ENTRIES];
LineEntry line_table[TRACK_SETS][TRACK_WAYS];
uint64_t clock_tick;

inline uint64_t hash64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

inline size_t line_set(uint64_t line) {
  return static_cast<size_t>(hash64(line) % TRACK_SETS);
}

LineEntry* find_line(uint64_t line) {
  LineEntry* set = line_table[line_set(line)];
  for (int w = 0; w < TRACK_WAYS; ++w)
    if (set[w].state != EMPTY && set[w].line == line)
      return &set[w];
  return nullptr;
}

LineEntry* allocate_line(uint64_t line) {
  LineEntry* set = line_table[line_set(line)];
  for (int w = 0; w < TRACK_WAYS; ++w)
    if (set[w].state == EMPTY)
      return &set[w];
  return set[0].age <= set[1].age ? &set[0] : &set[1];
}

PcEntry* lookup_pc(uint64_t ip) {
  PcEntry& e = pc_table[hash64(ip) % PC_ENTRIES];
  return e.valid && e.tag == ip ? &e : nullptr;
}

void record_outcome(uint64_t ip, bool useful) {
  PcEntry* e = lookup_pc(ip);
  if (e == nullptr)
    return;
  ++e->outcomes;
  if (useful)
    ++e->useful;
  if (e->outcomes >= 8) {
    if (e->useful * 4 >= e->outcomes * 3 && e->degree < MAX_DEGREE)
      ++e->degree;
    else if (e->useful * 5 <= e->outcomes * 2 && e->degree > MIN_DEGREE)
      --e->degree;
    e->outcomes = 0;
    e->useful = 0;
  }
}

bool target_line(uint64_t line, int64_t stride, int distance, uint64_t& target) {
  if (stride > 0) {
    const uint64_t step = static_cast<uint64_t>(stride);
    if (step > (UINT64_MAX - line) / static_cast<uint64_t>(distance))
      return false;
    target = line + step * static_cast<uint64_t>(distance);
    return true;
  }
  if (stride < 0) {
    const uint64_t step = static_cast<uint64_t>(-(stride + 1)) + 1;
    if (step > line / static_cast<uint64_t>(distance))
      return false;
    target = line - step * static_cast<uint64_t>(distance);
    return true;
  }
  return false;
}

void expire_pending() {
  for (int s = 0; s < TRACK_SETS; ++s) {
    for (int w = 0; w < TRACK_WAYS; ++w) {
      LineEntry& r = line_table[s][w];
      if (r.state == PENDING && clock_tick - r.age > PENDING_LIFETIME)
        r.state = EMPTY;
    }
  }
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(line_table, 0, sizeof(line_table));
  clock_tick = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++clock_tick;
  expire_pending();
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    LineEntry* r = find_line(line);
    if (r != nullptr && r->state == RESIDENT_PREFETCH) {
      record_outcome(r->owner_ip, true);
      r->state = EMPTY;
    }
  }

  PcEntry& e = pc_table[hash64(ip) % PC_ENTRIES];
  if (!e.valid || e.tag != ip) {
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    e.degree = 3;
    return;
  }

  const int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (stride == 0) {
    e.stride = 0;
    e.confidence = 0;
    e.last_line = line;
    return;
  }

  if (stride == e.stride) {
    if (e.confidence < 3)
      ++e.confidence;
  } else {
    e.stride = stride;
    e.confidence = 1;
  }

  if (e.confidence >= 2) {
    for (int d = 1; d <= e.degree; ++d) {
      uint64_t target;
      if (!target_line(line, stride, d, target))
        break;
      // Restrict predictions to the observed physical 4 KiB page.
      if ((target >> 6) != (line >> 6))
        break;
      LineEntry* old = find_line(target);
      if (old != nullptr && old->state != EMPTY)
        continue;
      if (prefetch_line(target << 6, 1) == 0)
        break;
      LineEntry* r = allocate_line(target);
      r->line = target;
      r->owner_ip = ip;
      r->age = clock_tick;
      r->state = PENDING;
    }
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    LineEntry* old = find_line(evicted_addr >> 6);
    if (old != nullptr && old->state == RESIDENT_PREFETCH) {
      record_outcome(old->owner_ip, false);
      old->state = EMPTY;
    }
  }

  const uint64_t line = addr >> 6;
  LineEntry* r = find_line(line);
  if (prefetch) {
    uint64_t owner = 0;
    if (r != nullptr && r->state == PENDING)
      owner = r->owner_ip;
    if (r == nullptr)
      r = allocate_line(line);
    r->line = line;
    r->owner_ip = owner;
    r->age = clock_tick;
    r->state = RESIDENT_PREFETCH;
  } else if (r != nullptr) {
    // A demand fill supersedes any tracked request for this line.
    r->state = EMPTY;
  }
}