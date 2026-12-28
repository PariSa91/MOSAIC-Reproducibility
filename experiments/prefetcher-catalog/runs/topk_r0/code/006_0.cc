#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 512;
constexpr int RECENT_COUNT = 1024;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 6;
constexpr int MIN_L1_DEPTH = 1;
constexpr int MAX_L1_DEPTH = 2;
constexpr int OUTCOME_WINDOW = 12;
constexpr uint16_t RECENT_WINDOW = 1024;
constexpr uint64_t MAX_STRIDE = 1ULL << 20;

enum RecentKind : uint8_t { RECENT_NONE = 0, RECENT_L1 = 1, RECENT_L2 = 2, RECENT_DEMAND = 3 };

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
  uint16_t stamp;
  uint16_t owner;
  uint16_t generation;
  uint8_t kind;
  bool valid;
};

static_assert(sizeof(Entry) * ENTRY_COUNT + sizeof(RecentLine) * RECENT_COUNT <= 32 * 1024,
              "Prefetcher metadata exceeds the 32 KiB budget");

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

inline uint16_t recent_age(const RecentLine &r) {
  return static_cast<uint16_t>(static_cast<uint16_t>(operate_count) - r.stamp);
}

inline bool recently_seen(uint64_t line) {
  const RecentLine &r = recent_slot(line);
  return r.valid && r.line == line && recent_age(r) <= RECENT_WINDOW;
}

void record_outcome(uint16_t owner, uint16_t generation, bool useful) {
  if (owner >= ENTRY_COUNT)
    return;

  Entry &e = entries[owner];
  if (!e.valid || e.generation != generation)
    return;

  if (e.outcomes < OUTCOME_WINDOW) {
    ++e.outcomes;
    if (useful)
      ++e.useful_outcomes;
  }
  if (e.outcomes < OUTCOME_WINDOW)
    return;

  const uint8_t good = e.useful_outcomes;
  if (good * 4 >= OUTCOME_WINDOW * 3) {
    if (e.degree < MAX_DEGREE)
      ++e.degree;
    if (e.l1_depth < MAX_L1_DEPTH)
      ++e.l1_depth;
  } else if (good * 4 <= OUTCOME_WINDOW) {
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
  if (!r.valid || r.line != line || r.kind != RECENT_L1)
    return;
  record_outcome(r.owner, r.generation, true);
  r.valid = false;
}

void mark_demand(uint64_t line) {
  RecentLine &r = recent_slot(line);
  r.line = line;
  r.stamp = static_cast<uint16_t>(operate_count);
  r.owner = 0;
  r.generation = 0;
  r.kind = RECENT_DEMAND;
  r.valid = true;
}

void remember_prefetch(uint64_t line, int owner, bool fill_l1) {
  RecentLine &r = recent_slot(line);
  r.line = line;
  r.stamp = static_cast<uint16_t>(operate_count);
  r.owner = static_cast<uint16_t>(owner);
  r.generation = entries[owner].generation;
  r.kind = fill_l1 ? RECENT_L1 : RECENT_L2;
  r.valid = true;
}

void resolve_eviction(uint64_t line) {
  RecentLine &r = recent_slot(line);
  if (!r.valid || r.line != line)
    return;
  if (r.kind == RECENT_L1)
    record_outcome(r.owner, r.generation, false);
  r.valid = false;
}

bool get_stride(uint64_t line, uint64_t last_line, int64_t &stride) {
  if (line >= last_line) {
    const uint64_t d = line - last_line;
    if (d == 0 || d > MAX_STRIDE)
      return false;
    stride = static_cast<int64_t>(d);
  } else {
    const uint64_t d = last_line - line;
    if (d > MAX_STRIDE)
      return false;
    stride = -static_cast<int64_t>(d);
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
    e.degree = 3;
    e.l1_depth = 1;
    return;
  }

  int64_t delta = 0;
  if (!get_stride(line, e.last_line, delta)) {
    if (line != e.last_line) {
      e.stride = 0;
      e.confidence = 0;
      e.crossed_page = false;
    }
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
      if (recently_seen(pf_line))
        continue;

      const bool fill_l1 = d <= e.l1_depth;
      if (prefetch_line(pf_line << 6, fill_l1 ? 1 : 0))
        remember_prefetch(pf_line, idx, fill_l1);
    }
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0)
    resolve_eviction(evicted_addr >> 6);
  if (!prefetch)
    mark_demand(addr >> 6);
}