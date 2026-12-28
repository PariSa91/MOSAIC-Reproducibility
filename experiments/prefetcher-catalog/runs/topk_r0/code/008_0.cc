#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 512;
constexpr int RECENT_COUNT = 2048;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 5;
constexpr int MIN_L1_DEPTH = 1;
constexpr int MAX_L1_DEPTH = 3;
constexpr int OUTCOME_WINDOW = 8;
constexpr uint64_t MAX_STRIDE = 1ULL << 20;
constexpr uint32_t DEMAND_WINDOW = 128;
constexpr uint32_t L2_WINDOW = 512;
constexpr uint32_t PENDING_WINDOW = 1024;

enum RecentKind : uint8_t {
  RECENT_NONE = 0,
  RECENT_DEMAND,
  RECENT_L1_PENDING,
  RECENT_L1_ACTIVE,
  RECENT_L2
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
  bool valid;
  bool crossed_page;
};

struct RecentLine {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner;
  uint16_t generation;
  uint8_t kind;
  bool valid;
};

Entry entries[ENTRY_COUNT];
RecentLine recent[RECENT_COUNT];
uint32_t operate_count;

inline int entry_index(uint64_t ip) {
  uint64_t h = ip ^ (ip >> 17) ^ (ip >> 31) ^ (ip >> 47);
  h *= 0x9e3779b97f4a7c15ULL;
  return static_cast<int>((h ^ (h >> 29)) % ENTRY_COUNT);
}

inline RecentLine &recent_slot(uint64_t line) {
  return recent[line % RECENT_COUNT];
}

inline bool recently_seen(uint64_t line) {
  const RecentLine &r = recent_slot(line);
  if (!r.valid || r.line != line)
    return false;

  const uint32_t age = static_cast<uint32_t>(operate_count - r.stamp);
  switch (r.kind) {
    case RECENT_DEMAND:     return age <= DEMAND_WINDOW;
    case RECENT_L1_PENDING: return age <= PENDING_WINDOW;
    case RECENT_L1_ACTIVE:  return true;
    case RECENT_L2:         return age <= L2_WINDOW;
    default:                return false;
  }
}

void record_outcome(uint16_t owner_index, uint16_t generation, bool useful) {
  if (owner_index >= ENTRY_COUNT)
    return;

  Entry &e = entries[owner_index];
  if (!e.valid || e.generation != generation)
    return;

  if (e.outcomes < OUTCOME_WINDOW) {
    ++e.outcomes;
    if (useful)
      ++e.useful_outcomes;
  }
  if (e.outcomes < OUTCOME_WINDOW)
    return;

  if (e.useful_outcomes >= 5) {
    if (e.degree < MAX_DEGREE)
      ++e.degree;
    if (e.l1_depth < MAX_L1_DEPTH)
      ++e.l1_depth;
  } else if (e.useful_outcomes <= 2) {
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
  RecentLine &r = recent_slot(line);
  if (!r.valid || r.line != line)
    return;
  if (r.kind == RECENT_L1_PENDING || r.kind == RECENT_L1_ACTIVE)
    record_outcome(r.owner, r.generation, true);
  r.valid = false;
}

void mark_demand(uint64_t line) {
  RecentLine &r = recent_slot(line);
  r.line = line;
  r.stamp = operate_count;
  r.owner = 0;
  r.generation = 0;
  r.kind = RECENT_DEMAND;
  r.valid = true;
}

void remember_prefetch(uint64_t line, int owner_index, bool fill_l1) {
  RecentLine &r = recent_slot(line);
  r.line = line;
  r.stamp = operate_count;
  r.owner = static_cast<uint16_t>(owner_index);
  r.generation = entries[owner_index].generation;
  r.kind = fill_l1 ? RECENT_L1_PENDING : RECENT_L2;
  r.valid = true;
}

void resolve_eviction(uint64_t line) {
  RecentLine &r = recent_slot(line);
  if (!r.valid || r.line != line)
    return;
  if (r.kind == RECENT_L1_PENDING || r.kind == RECENT_L1_ACTIVE)
    record_outcome(r.owner, r.generation, false);
  r.valid = false;
}

bool make_prediction(uint64_t line, int64_t stride, int distance,
                     uint64_t &predicted) {
  const uint64_t steps = static_cast<uint64_t>(distance);
  if (stride > 0) {
    const uint64_t amount = static_cast<uint64_t>(stride) * steps;
    if (line > UINT64_MAX - amount)
      return false;
    predicted = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-stride) * steps;
    if (line < amount)
      return false;
    predicted = line - amount;
  }
  return true;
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
  Entry &e = entries[idx];
  if (!e.valid || e.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    if (generation == 0)
      generation = 1;
    e = Entry{};
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    e.generation = generation;
    e.degree = 2;
    e.l1_depth = 1;
    return;
  }

  int64_t delta = 0;
  bool stride_in_range = true;
  if (line > e.last_line) {
    const uint64_t difference = line - e.last_line;
    if (difference > MAX_STRIDE)
      stride_in_range = false;
    else
      delta = static_cast<int64_t>(difference);
  } else if (line < e.last_line) {
    const uint64_t difference = e.last_line - line;
    if (difference > MAX_STRIDE)
      stride_in_range = false;
    else
      delta = -static_cast<int64_t>(difference);
  }

  if (!stride_in_range) {
    e.stride = 0;
    e.confidence = 0;
    e.crossed_page = false;
    e.last_line = line;
    return;
  }

  if (delta != 0) {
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
        uint64_t pf_line;
        if (!make_prediction(line, e.stride, d, pf_line))
          break;
        if ((pf_line >> 6) != (line >> 6) && !e.crossed_page)
          break;
        if (recently_seen(pf_line))
          continue;

        const bool fill_l1 = d <= e.l1_depth;
        if (prefetch_line(pf_line << 6, fill_l1 ? 1 : 0))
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

  const uint64_t line = addr >> 6;
  if (prefetch) {
    RecentLine &r = recent_slot(line);
    if (r.valid && r.line == line && r.kind == RECENT_L1_PENDING)
      r.kind = RECENT_L1_ACTIVE;
  } else {
    mark_demand(line);
  }
}