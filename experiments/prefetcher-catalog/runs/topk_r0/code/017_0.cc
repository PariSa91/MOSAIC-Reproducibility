#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 256;
constexpr int RECENT_COUNT = 512;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 5;
constexpr int MIN_L1_DEPTH = 1;
constexpr int MAX_L1_DEPTH = 2;
constexpr int OUTCOME_WINDOW = 8;
constexpr int64_t MAX_STRIDE = (1LL << 20);
constexpr uint32_t DEMAND_WINDOW = 16;
constexpr uint32_t PREFETCH_WINDOW = 512;

enum RecentKind : uint8_t {
  RECENT_NONE = 0,
  RECENT_L1_PREFETCH = 1,
  RECENT_L2_PREFETCH = 2,
  RECENT_DEMAND = 3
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
  uint8_t crossed_page;
  uint8_t valid;
};

struct RecentLine {
  uint64_t line;
  uint32_t stamp;
  uint16_t generation;
  uint16_t owner;
  uint8_t kind;
  uint8_t valid;
};

Entry entries[ENTRY_COUNT];
RecentLine recent[RECENT_COUNT];
uint32_t operate_count;

inline int entry_index(uint64_t ip) {
  uint64_t h = ip ^ (ip >> 17) ^ (ip >> 31) ^ (ip >> 47);
  h *= 0x9e3779b97f4a7c15ULL;
  return static_cast<int>((h ^ (h >> 29)) % ENTRY_COUNT);
}

inline RecentLine& recent_slot(uint64_t line) {
  uint64_t h = line ^ (line >> 9) ^ (line >> 18) ^ (line >> 33);
  return recent[h & (RECENT_COUNT - 1)];
}

inline bool recently_seen(uint64_t line) {
  const RecentLine& r = recent_slot(line);
  if (!r.valid || r.line != line)
    return false;
  const uint32_t age = operate_count - r.stamp;
  if (r.kind == RECENT_DEMAND)
    return age <= DEMAND_WINDOW;
  return (r.kind == RECENT_L1_PREFETCH || r.kind == RECENT_L2_PREFETCH) &&
         age <= PREFETCH_WINDOW;
}

inline bool compute_delta(uint64_t line, uint64_t previous, int64_t& delta) {
  if (line >= previous) {
    const uint64_t distance = line - previous;
    if (distance > static_cast<uint64_t>(MAX_STRIDE))
      return false;
    delta = static_cast<int64_t>(distance);
  } else {
    const uint64_t distance = previous - line;
    if (distance > static_cast<uint64_t>(MAX_STRIDE))
      return false;
    delta = -static_cast<int64_t>(distance);
  }
  return true;
}

inline bool predict_line(uint64_t line, int64_t stride, int distance,
                         uint64_t& result) {
  if (stride > 0) {
    const uint64_t step = static_cast<uint64_t>(stride) *
                          static_cast<uint64_t>(distance);
    if (line > UINT64_MAX - step)
      return false;
    result = line + step;
  } else {
    const uint64_t step = static_cast<uint64_t>(-stride) *
                          static_cast<uint64_t>(distance);
    if (line < step)
      return false;
    result = line - step;
  }
  return true;
}

void record_outcome(uint16_t owner_index, uint16_t generation, bool useful) {
  if (owner_index >= ENTRY_COUNT)
    return;

  Entry& e = entries[owner_index];
  if (!e.valid || e.generation != generation)
    return;

  if (e.outcomes < OUTCOME_WINDOW) {
    ++e.outcomes;
    if (useful)
      ++e.useful_outcomes;
  }
  if (e.outcomes < OUTCOME_WINDOW)
    return;

  if (e.useful_outcomes * 4 >= OUTCOME_WINDOW * 3) {
    if (e.degree < MAX_DEGREE)
      ++e.degree;
    if (e.l1_depth < MAX_L1_DEPTH && e.l1_depth < e.degree)
      ++e.l1_depth;
  } else if (e.useful_outcomes * 4 <= OUTCOME_WINDOW) {
    if (e.l1_depth > MIN_L1_DEPTH)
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
  RecentLine& r = recent_slot(line);
  if (!r.valid || r.line != line || r.kind != RECENT_L1_PREFETCH)
    return;
  record_outcome(r.owner, r.generation, true);
  r.valid = 0;
  r.kind = RECENT_NONE;
}

void mark_demand(uint64_t line) {
  RecentLine& r = recent_slot(line);
  r.line = line;
  r.stamp = operate_count;
  r.owner = 0;
  r.generation = 0;
  r.kind = RECENT_DEMAND;
  r.valid = 1;
}

void remember_prefetch(uint64_t line, int owner_index, bool fill_l1) {
  RecentLine& r = recent_slot(line);
  r.line = line;
  r.stamp = operate_count;
  r.owner = static_cast<uint16_t>(owner_index);
  r.generation = entries[owner_index].generation;
  r.kind = fill_l1 ? RECENT_L1_PREFETCH : RECENT_L2_PREFETCH;
  r.valid = 1;
}

void resolve_eviction(uint64_t line) {
  RecentLine& r = recent_slot(line);
  if (!r.valid || r.line != line || r.kind != RECENT_L1_PREFETCH)
    return;
  record_outcome(r.owner, r.generation, false);
  r.valid = 0;
  r.kind = RECENT_NONE;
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
  mark_demand(line);

  const int idx = entry_index(ip);
  Entry& e = entries[idx];
  if (!e.valid || e.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    if (generation == 0)
      generation = 1;
    e = Entry{};
    e.valid = 1;
    e.tag = ip;
    e.last_line = line;
    e.generation = generation;
    e.degree = 2;
    e.l1_depth = 1;
    return;
  }

  int64_t delta = 0;
  if (!compute_delta(line, e.last_line, delta)) {
    e.stride = 0;
    e.confidence = 0;
    e.crossed_page = 0;
    e.last_line = line;
    return;
  }
  if (delta == 0)
    return;

  const bool crossed = (line >> 6) != (e.last_line >> 6);
  if (delta == e.stride) {
    if (e.confidence < 3)
      ++e.confidence;
    if (crossed)
      e.crossed_page = 1;
  } else {
    e.stride = delta;
    e.confidence = 1;
    e.crossed_page = crossed ? 1 : 0;
  }

  if (e.confidence >= 2 && e.stride != 0) {
    for (int d = 1; d <= e.degree; ++d) {
      uint64_t pf_line = 0;
      if (!predict_line(line, e.stride, d, pf_line))
        break;
      if ((pf_line >> 6) != (line >> 6) && !e.crossed_page)
        break;
      if (recently_seen(pf_line))
        continue;

      const bool fill_l1 = d <= e.l1_depth;
      if (prefetch_line(pf_line << 6, fill_l1 ? 1 : 0))
        remember_prefetch(pf_line, idx, fill_l1);
      else
        break;
    }
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0)
    resolve_eviction(evicted_addr >> 6);

  const uint64_t line = addr >> 6;
  if (!prefetch) {
    mark_demand(line);
    return;
  }

  RecentLine& r = recent_slot(line);
  if (r.valid && r.line == line &&
      (r.kind == RECENT_L1_PREFETCH || r.kind == RECENT_L2_PREFETCH))
    r.stamp = operate_count;
}