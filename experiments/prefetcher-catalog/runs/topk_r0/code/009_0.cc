#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 256;
constexpr int RECENT_COUNT = 1024;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 6;
constexpr int MAX_L1_DEPTH = 3;
constexpr int OUTCOME_WINDOW = 12;
constexpr int64_t MAX_STRIDE = (1LL << 20);
constexpr uint32_t DEMAND_WINDOW = 64;
constexpr uint32_t PREFETCH_WINDOW = 1024;

enum : uint8_t {
  ENTRY_VALID = 1,
  ENTRY_CROSSED_PAGE = 2,
  RECENT_VALID = 1,
  RECENT_L1 = 2,
  RECENT_DEMAND = 4
};

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint16_t generation;
  uint8_t confidence;
  uint8_t degree;
  uint8_t l1_depth;
  uint8_t outcomes;
  uint8_t useful_outcomes;
  uint8_t flags;
};

Entry entries[ENTRY_COUNT];
// Structure-of-arrays keeps the recent-line tracking table compact.
uint64_t recent_line[RECENT_COUNT];
uint32_t recent_stamp[RECENT_COUNT];
uint16_t recent_generation[RECENT_COUNT];
uint8_t recent_owner[RECENT_COUNT];
uint8_t recent_state[RECENT_COUNT];
uint32_t operate_count;

inline int entry_index(uint64_t ip) {
  uint64_t h = ip ^ (ip >> 17) ^ (ip >> 31) ^ (ip >> 47);
  h *= 0x9e3779b97f4a7c15ULL;
  return static_cast<int>((h ^ (h >> 29)) % ENTRY_COUNT);
}

inline int recent_index(uint64_t line) {
  return static_cast<int>(line % RECENT_COUNT);
}

inline bool recently_seen(uint64_t line) {
  const int slot = recent_index(line);
  if (!(recent_state[slot] & RECENT_VALID) || recent_line[slot] != line)
    return false;

  const uint32_t age = operate_count - recent_stamp[slot];
  if (recent_state[slot] & RECENT_DEMAND)
    return age <= DEMAND_WINDOW;
  return age <= PREFETCH_WINDOW;
}

void record_outcome(uint8_t owner_index, uint16_t generation, bool useful) {
  Entry &e = entries[owner_index];
  if (!(e.flags & ENTRY_VALID) || e.generation != generation)
    return;

  if (e.outcomes < OUTCOME_WINDOW) {
    ++e.outcomes;
    if (useful)
      ++e.useful_outcomes;
  }
  if (e.outcomes < OUTCOME_WINDOW)
    return;

  if (e.useful_outcomes * 3 >= OUTCOME_WINDOW * 2) {
    if (e.degree < MAX_DEGREE)
      ++e.degree;
    if (e.l1_depth < MAX_L1_DEPTH && e.l1_depth < e.degree)
      ++e.l1_depth;
  } else if (e.useful_outcomes * 6 <= OUTCOME_WINDOW) {
    if (e.l1_depth > 0)
      --e.l1_depth;
    else if (e.degree > MIN_DEGREE)
      --e.degree;
  }

  if (e.l1_depth > e.degree)
    e.l1_depth = e.degree;
  e.outcomes = 0;
  e.useful_outcomes = 0;
}

void resolve_useful(uint64_t line) {
  const int slot = recent_index(line);
  const uint8_t state = recent_state[slot];
  if (!(state & RECENT_VALID) || recent_line[slot] != line)
    return;

  if (state & RECENT_L1)
    record_outcome(recent_owner[slot], recent_generation[slot], true);
  recent_state[slot] = 0;
}

void mark_demand(uint64_t line) {
  const int slot = recent_index(line);
  recent_line[slot] = line;
  recent_stamp[slot] = operate_count;
  recent_owner[slot] = 0;
  recent_generation[slot] = 0;
  recent_state[slot] = RECENT_VALID | RECENT_DEMAND;
}

void remember_prefetch(uint64_t line, int owner_index, bool fill_l1) {
  const int slot = recent_index(line);
  recent_line[slot] = line;
  recent_stamp[slot] = operate_count;
  recent_owner[slot] = static_cast<uint8_t>(owner_index);
  recent_generation[slot] = entries[owner_index].generation;
  recent_state[slot] = RECENT_VALID | (fill_l1 ? RECENT_L1 : 0);
}

void resolve_eviction(uint64_t line) {
  const int slot = recent_index(line);
  const uint8_t state = recent_state[slot];
  if (!(state & RECENT_VALID) || recent_line[slot] != line)
    return;

  if (state & RECENT_L1)
    record_outcome(recent_owner[slot], recent_generation[slot], false);
  recent_state[slot] = 0;
}
}  // namespace

void pf_init() {
  memset(entries, 0, sizeof(entries));
  memset(recent_line, 0, sizeof(recent_line));
  memset(recent_stamp, 0, sizeof(recent_stamp));
  memset(recent_generation, 0, sizeof(recent_generation));
  memset(recent_owner, 0, sizeof(recent_owner));
  memset(recent_state, 0, sizeof(recent_state));
  operate_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_count;

  const uint64_t line = addr >> 6;
  if (useful_prefetch)
    resolve_useful(line);
  mark_demand(line);

  const int idx = entry_index(ip);
  Entry &e = entries[idx];
  if (!(e.flags & ENTRY_VALID) || e.tag != ip) {
    uint16_t next_generation = static_cast<uint16_t>(e.generation + 1);
    if (next_generation == 0)
      next_generation = 1;
    e = Entry{};
    e.tag = ip;
    e.last_line = line;
    e.generation = next_generation;
    e.degree = 2;
    e.l1_depth = 1;
    e.flags = ENTRY_VALID;
    return;
  }

  const int64_t delta = static_cast<int64_t>(line) -
                        static_cast<int64_t>(e.last_line);
  if (delta != 0) {
    if (delta > MAX_STRIDE || delta < -MAX_STRIDE) {
      e.stride = 0;
      e.confidence = 0;
      e.flags &= static_cast<uint8_t>(~ENTRY_CROSSED_PAGE);
      e.last_line = line;
      return;
    }

    const bool crossed = (line >> 6) != (e.last_line >> 6);
    if (delta == e.stride) {
      if (e.confidence < 3)
        ++e.confidence;
      if (crossed)
        e.flags |= ENTRY_CROSSED_PAGE;
    } else {
      e.stride = delta;
      e.confidence = 1;
      if (crossed)
        e.flags |= ENTRY_CROSSED_PAGE;
      else
        e.flags &= static_cast<uint8_t>(~ENTRY_CROSSED_PAGE);
    }

    if (e.confidence >= 2 && e.stride != 0) {
      for (int d = 1; d <= e.degree; ++d) {
        const int64_t predicted = static_cast<int64_t>(line) + e.stride * d;
        if (predicted < 0)
          break;

        const uint64_t pf_line = static_cast<uint64_t>(predicted);
        if ((pf_line >> 6) != (line >> 6) &&
            !(e.flags & ENTRY_CROSSED_PAGE))
          break;
        if (recently_seen(pf_line))
          continue;

        const bool fill_l1 = d <= e.l1_depth;
        if (!prefetch_line(pf_line << 6, fill_l1 ? 1 : 0))
          break;
        remember_prefetch(pf_line, idx, fill_l1);
      }
    }
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0)
    resolve_eviction(evicted_addr >> 6);
  if (!prefetch)
    mark_demand(addr >> 6);
}