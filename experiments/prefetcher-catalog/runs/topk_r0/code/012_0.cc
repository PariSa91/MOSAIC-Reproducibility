#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 384;
constexpr int RECENT_COUNT = 768;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 4;
constexpr int MIN_L1_DEPTH = 1;
constexpr int MAX_L1_DEPTH = 2;
constexpr int OUTCOME_WINDOW = 8;
constexpr uint32_t RECENT_WINDOW = 1024;
constexpr uint64_t MAX_STRIDE = 1ULL << 20;

enum RecentKind : uint8_t { RECENT_NONE = 0, RECENT_L1 = 1, RECENT_L2 = 2 };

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

inline bool recent_is_live(const RecentLine &r) {
  return r.valid &&
         static_cast<uint32_t>(operate_count - r.stamp) <= RECENT_WINDOW;
}

inline bool is_outstanding(uint64_t line) {
  const RecentLine &r = recent_slot(line);
  return recent_is_live(r) && r.line == line;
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
  RecentLine &r = recent_slot(line);
  if (!recent_is_live(r) || r.line != line || r.kind != RECENT_L1)
    return;
  record_outcome(r.owner, r.generation, true);
  r.valid = false;
}

void resolve_eviction(uint64_t line) {
  RecentLine &r = recent_slot(line);
  if (!recent_is_live(r) || r.line != line)
    return;
  if (r.kind == RECENT_L1)
    record_outcome(r.owner, r.generation, false);
  r.valid = false;
}

void resolve_demand_fill(uint64_t line) {
  RecentLine &r = recent_slot(line);
  if (!recent_is_live(r) || r.line != line)
    return;
  if (r.kind == RECENT_L1)
    record_outcome(r.owner, r.generation, false);
  r.valid = false;
}

void remember_prefetch(uint64_t line, int owner, bool fill_l1) {
  RecentLine &r = recent_slot(line);
  r.line = line;
  r.stamp = operate_count;
  r.owner = static_cast<uint16_t>(owner);
  r.generation = entries[owner].generation;
  r.kind = fill_l1 ? RECENT_L1 : RECENT_L2;
  r.valid = true;
}

inline bool add_stride(uint64_t line, int64_t stride, int distance,
                       uint64_t &predicted) {
  const uint64_t magnitude = static_cast<uint64_t>(stride > 0 ? stride : -stride);
  const uint64_t step = magnitude * static_cast<uint64_t>(distance);
  if (stride > 0) {
    if (line > ~uint64_t{0} - step)
      return false;
    predicted = line + step;
  } else {
    if (line < step)
      return false;
    predicted = line - step;
  }
  return predicted <= (~uint64_t{0} >> 6);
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
    e.degree = 2;
    e.l1_depth = 1;
    return;
  }

  int64_t delta = 0;
  if (line >= e.last_line) {
    const uint64_t d = line - e.last_line;
    if (d > MAX_STRIDE) {
      e.stride = 0;
      e.confidence = 0;
      e.crossed_page = false;
      e.last_line = line;
      return;
    }
    delta = static_cast<int64_t>(d);
  } else {
    const uint64_t d = e.last_line - line;
    if (d > MAX_STRIDE) {
      e.stride = 0;
      e.confidence = 0;
      e.crossed_page = false;
      e.last_line = line;
      return;
    }
    delta = -static_cast<int64_t>(d);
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
      int issued = 0;
      for (int d = 1; d <= e.degree && issued < 4; ++d) {
        uint64_t pf_line;
        if (!add_stride(line, e.stride, d, pf_line))
          break;
        if ((pf_line >> 6) != (line >> 6) && !e.crossed_page)
          break;
        if (is_outstanding(pf_line))
          continue;

        const bool fill_l1 = d <= e.l1_depth;
        if (!prefetch_line(pf_line << 6, fill_l1 ? 1 : 0))
          break;
        remember_prefetch(pf_line, idx, fill_l1);
        ++issued;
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
    resolve_demand_fill(addr >> 6);
}