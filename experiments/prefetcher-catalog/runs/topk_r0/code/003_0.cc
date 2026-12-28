#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 512;
constexpr int RECENT_COUNT = 512;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 4;
constexpr uint32_t RECENT_WINDOW = 512;
constexpr uint8_t FEEDBACK_WINDOW = 16;
constexpr int64_t MAX_STRIDE = (1LL << 16);

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  uint8_t confidence;
  uint8_t degree;
  uint8_t issued_count;
  uint8_t useful_count;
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

inline bool was_recently_issued(uint64_t line) {
  const RecentPrefetch &p = recent_slot(line);
  return p.valid && p.line == line &&
         static_cast<uint32_t>(operate_count - p.stamp) <= RECENT_WINDOW;
}

void clear_recent(uint64_t line) {
  RecentPrefetch &p = recent_slot(line);
  if (p.valid && p.line == line)
    p.valid = false;
}

void record_useful(uint64_t line) {
  RecentPrefetch &p = recent_slot(line);
  if (!p.valid || p.line != line || !p.fill_l1 ||
      static_cast<uint32_t>(operate_count - p.stamp) > RECENT_WINDOW)
    return;

  if (p.owner < ENTRY_COUNT) {
    Entry &owner = entries[p.owner];
    if (owner.valid && owner.generation == p.generation &&
        owner.useful_count < FEEDBACK_WINDOW)
      ++owner.useful_count;
  }
  p.valid = false;
}

void record_issued(uint64_t line, int owner_index, bool fill_l1) {
  RecentPrefetch &p = recent_slot(line);
  p.line = line;
  p.stamp = operate_count;
  p.owner = static_cast<uint16_t>(owner_index);
  p.generation = entries[owner_index].generation;
  p.fill_l1 = fill_l1;
  p.valid = true;

  if (!fill_l1)
    return;

  Entry &owner = entries[owner_index];
  if (owner.issued_count < FEEDBACK_WINDOW)
    ++owner.issued_count;

  if (owner.issued_count >= FEEDBACK_WINDOW) {
    if (owner.useful_count * 4 < owner.issued_count) {
      if (owner.degree > MIN_DEGREE)
        --owner.degree;
    } else if (owner.useful_count * 2 >= owner.issued_count) {
      if (owner.degree < MAX_DEGREE)
        ++owner.degree;
    }
    owner.issued_count = 0;
    owner.useful_count = 0;
  }
}

void initialize_entry(Entry &e, uint64_t ip, uint64_t line) {
  uint16_t generation = static_cast<uint16_t>(e.generation + 1);
  if (generation == 0)
    generation = 1;
  e = {};
  e.valid = true;
  e.tag = ip;
  e.last_line = line;
  e.degree = 2;
  e.generation = generation;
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
    record_useful(line);
  clear_recent(line);

  const int idx = entry_index(ip);
  Entry &e = entries[idx];
  if (!e.valid || e.tag != ip) {
    initialize_entry(e, ip, line);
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
      e.stride = static_cast<int32_t>(delta);
      e.confidence = 1;
      e.crossed_page = crossed;
    }

    if (e.confidence >= 2 && e.stride != 0) {
      for (int d = 1; d <= e.degree; ++d) {
        const int64_t predicted = static_cast<int64_t>(line) +
                                 static_cast<int64_t>(e.stride) * d;
        if (predicted < 0)
          break;

        const uint64_t pf_line = static_cast<uint64_t>(predicted);
        if ((pf_line >> 6) != (line >> 6) && !e.crossed_page)
          break;
        if (was_recently_issued(pf_line))
          continue;

        const bool fill_l1 = d <= 2;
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
    clear_recent(evicted_addr >> 6);
}