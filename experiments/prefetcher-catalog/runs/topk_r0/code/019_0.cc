#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 512;
constexpr int PENDING_COUNT = 2048;
constexpr int RECENT_COUNT = 1024;
constexpr int ISSUE_COUNT = 2048;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 5;
constexpr int MAX_L1_DEPTH = 2;
constexpr int MIN_L1_DEPTH = 1;
constexpr int OUTCOME_WINDOW = 8;
constexpr int64_t MAX_STRIDE = (1LL << 16);
constexpr uint32_t DEMAND_WINDOW = 16;
constexpr uint32_t ISSUE_WINDOW = 512;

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
  bool crossed_page;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  bool valid;
};

struct TimedLine {
  uint64_t line;
  uint32_t stamp;
  bool valid;
};

struct IssuedLine {
  uint64_t line;
  uint32_t stamp;
  bool valid;
};

Entry entries[ENTRY_COUNT];
Pending pending[PENDING_COUNT];
TimedLine recent_demand[RECENT_COUNT];
IssuedLine issued[ISSUE_COUNT];
uint32_t operate_count;

inline uint64_t mix(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

inline int entry_index(uint64_t ip) {
  return static_cast<int>(mix(ip) % ENTRY_COUNT);
}

inline int pending_index(uint64_t line) {
  return static_cast<int>(mix(line) & (PENDING_COUNT - 1));
}

inline int demand_index(uint64_t line) {
  return static_cast<int>(mix(line ^ 0x6a09e667f3bcc909ULL) & (RECENT_COUNT - 1));
}

inline int issue_index(uint64_t line) {
  return static_cast<int>(mix(line ^ 0xbb67ae8584caa73bULL) & (ISSUE_COUNT - 1));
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

  if (e.useful_outcomes >= 6) {
    if (e.degree < MAX_DEGREE)
      ++e.degree;
    if (e.l1_depth < MAX_L1_DEPTH && e.l1_depth < e.degree)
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
  Pending &p = pending[pending_index(line)];
  if (!p.valid || p.line != line)
    return;
  record_outcome(p.owner, p.generation, true);
  p.valid = false;
}

void resolve_eviction(uint64_t line) {
  Pending &p = pending[pending_index(line)];
  if (!p.valid || p.line != line)
    return;
  record_outcome(p.owner, p.generation, false);
  p.valid = false;
}

void clear_pending(uint64_t line) {
  Pending &p = pending[pending_index(line)];
  if (p.valid && p.line == line)
    p.valid = false;
}

void mark_demand(uint64_t line) {
  TimedLine &r = recent_demand[demand_index(line)];
  r.line = line;
  r.stamp = operate_count;
  r.valid = true;
}

inline bool recently_demanded(uint64_t line) {
  const TimedLine &r = recent_demand[demand_index(line)];
  return r.valid && r.line == line &&
         static_cast<uint32_t>(operate_count - r.stamp) <= DEMAND_WINDOW;
}

inline bool recently_issued(uint64_t line) {
  const IssuedLine &r = issued[issue_index(line)];
  return r.valid && r.line == line &&
         static_cast<uint32_t>(operate_count - r.stamp) <= ISSUE_WINDOW;
}

void remember_issue(uint64_t line) {
  IssuedLine &r = issued[issue_index(line)];
  r.line = line;
  r.stamp = operate_count;
  r.valid = true;
}

void remember_pending(uint64_t line, int owner_index) {
  Pending &p = pending[pending_index(line)];
  p.line = line;
  p.owner = static_cast<uint16_t>(owner_index);
  p.generation = entries[owner_index].generation;
  p.valid = true;
}

void clear_issue(uint64_t line) {
  IssuedLine &r = issued[issue_index(line)];
  if (r.valid && r.line == line)
    r.valid = false;
}
}  // namespace

void pf_init() {
  memset(entries, 0, sizeof(entries));
  memset(pending, 0, sizeof(pending));
  memset(recent_demand, 0, sizeof(recent_demand));
  memset(issued, 0, sizeof(issued));
  operate_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_count;

  const uint64_t line = addr >> 6;
  if (useful_prefetch)
    resolve_useful(line);
  else
    clear_pending(line);
  clear_issue(line);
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

  const int64_t delta = static_cast<int64_t>(line) -
                        static_cast<int64_t>(e.last_line);
  if (delta == 0)
    return;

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
      if (recently_demanded(pf_line) || recently_issued(pf_line))
        continue;

      const bool fill_l1 = d <= e.l1_depth;
      if (prefetch_line(pf_line << 6, fill_l1 ? 1 : 0)) {
        remember_issue(pf_line);
        if (fill_l1)
          remember_pending(pf_line, idx);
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
  if (!prefetch) {
    mark_demand(line);
    clear_pending(line);
  }
}