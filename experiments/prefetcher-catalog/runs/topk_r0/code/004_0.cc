#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 256;
constexpr int RECENT_COUNT = 512;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 6;
constexpr int MAX_L1_DEPTH = 3;
constexpr int MIN_L1_DEPTH = 1;
constexpr int OUTCOME_WINDOW = 8;
constexpr uint32_t RECENT_WINDOW = 4096;
constexpr int64_t MAX_STRIDE = (1LL << 20);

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
  bool valid;
  bool crossed_page;
};

struct RecentPrefetch {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner;
  uint16_t generation;
  bool valid;
  bool fill_l1;
};

Entry entries[ENTRY_COUNT];
RecentPrefetch recent[RECENT_COUNT];
uint32_t operate_count;

inline int entry_index(uint64_t ip) {
  uint64_t h = ip ^ (ip >> 17) ^ (ip >> 31) ^ (ip >> 47);
  h *= 0x9e3779b97f4a7c15ULL;
  return static_cast<int>((h ^ (h >> 29)) % ENTRY_COUNT);
}

inline RecentPrefetch &recent_slot(uint64_t line) {
  return recent[line % RECENT_COUNT];
}

inline bool is_recent(uint64_t line) {
  const RecentPrefetch &p = recent_slot(line);
  return p.valid && p.line == line &&
         static_cast<uint32_t>(operate_count - p.stamp) <= RECENT_WINDOW;
}

void record_outcome(uint16_t owner_index, uint16_t generation, bool useful) {
  if (owner_index >= ENTRY_COUNT)
    return;

  Entry &owner = entries[owner_index];
  if (!owner.valid || owner.generation != generation)
    return;

  if (owner.outcomes < OUTCOME_WINDOW) {
    ++owner.outcomes;
    if (useful)
      ++owner.useful_outcomes;
  }

  if (owner.outcomes >= OUTCOME_WINDOW) {
    const uint8_t count = owner.useful_outcomes;
    if (count * 4 >= OUTCOME_WINDOW * 3) {
      if (owner.degree < MAX_DEGREE)
        ++owner.degree;
      if (owner.l1_depth < MAX_L1_DEPTH)
        ++owner.l1_depth;
    } else if (count * 4 <= OUTCOME_WINDOW) {
      if (owner.l1_depth > MIN_L1_DEPTH)
        --owner.l1_depth;
      else if (owner.degree > MIN_DEGREE)
        --owner.degree;
    }
    owner.outcomes = 0;
    owner.useful_outcomes = 0;
  }
}

void resolve_useful(uint64_t line) {
  RecentPrefetch &p = recent_slot(line);
  if (!p.valid || p.line != line)
    return;

  if (p.fill_l1)
    record_outcome(p.owner, p.generation, true);
  p.valid = false;
}

void record_issued(uint64_t line, int owner_index, bool fill_l1) {
  RecentPrefetch &p = recent_slot(line);
  p.line = line;
  p.stamp = operate_count;
  p.owner = static_cast<uint16_t>(owner_index);
  p.generation = entries[owner_index].generation;
  p.valid = true;
  p.fill_l1 = fill_l1;
}

void clear_demanded_line(uint64_t line) {
  RecentPrefetch &p = recent_slot(line);
  if (p.valid && p.line == line)
    p.valid = false;
}

void resolve_eviction(uint64_t line) {
  RecentPrefetch &p = recent_slot(line);
  if (!p.valid || p.line != line)
    return;

  if (p.fill_l1)
    record_outcome(p.owner, p.generation, false);
  p.valid = false;
}
}  // namespace

void pf_init() {
  memset(entries, 0, sizeof(entries));
  memset(recent, 0, sizeof(recent));
  operate_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_count;

  const uint64_t line = addr >> 6;
  if (useful_prefetch)
    resolve_useful(line);
  clear_demanded_line(line);

  const int idx = entry_index(ip);
  Entry &e = entries[idx];
  if (!e.valid || e.tag != ip) {
    uint16_t next_generation = static_cast<uint16_t>(e.generation + 1);
    if (next_generation == 0)
      next_generation = 1;
    e = Entry{};
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    e.generation = next_generation;
    e.degree = 3;
    e.l1_depth = 1;
    return;
  }

  const int64_t delta = static_cast<int64_t>(line) -
                        static_cast<int64_t>(e.last_line);
  if (delta != 0) {
    if (delta > MAX_STRIDE || delta < -MAX_STRIDE) {
      e.stride = 0;
      e.confidence = 0;
      e.crossed_page = false;
      e.last_line = line;
      return;
    }

    const bool crossed = (line >> 6) != (e.last_line >> 6);
    if (delta == e.stride) {
      if (e.confidence < 3)
        ++e.confidence;
      if (crossed)
        e.crossed_page = true;
    } else {
      e.stride = delta;
      e.confidence = 1;
      e.crossed_page = crossed;
    }

    if (e.confidence >= 2 && e.stride != 0) {
      for (int d = 1; d <= e.degree; ++d) {
        const int64_t predicted = static_cast<int64_t>(line) + e.stride * d;
        if (predicted < 0)
          break;

        const uint64_t pf_line = static_cast<uint64_t>(predicted);
        if ((pf_line >> 6) != (line >> 6) && !e.crossed_page)
          break;
        if (is_recent(pf_line))
          continue;

        const bool fill_l1 = d <= e.l1_depth;
        if (prefetch_line(pf_line << 6, fill_l1 ? 1 : 0))
          record_issued(pf_line, idx, fill_l1);
      }
    }
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0)
    resolve_eviction(evicted_addr >> 6);
}