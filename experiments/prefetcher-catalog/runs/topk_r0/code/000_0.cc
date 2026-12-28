#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 2048;
constexpr int MAX_DEGREE = 4;
constexpr int MIN_DEGREE = 1;
constexpr int MAP_COUNT = 8192;
constexpr uint64_t RECENT_WINDOW = 256;

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint16_t issued_window;
  uint16_t useful_window;
  uint8_t confidence;
  uint8_t degree;
  bool valid;
  bool crossed_page;
};

struct IssuedPrefetch {
  uint64_t line;
  uint64_t owner_tag;
  uint64_t stamp;
  uint16_t owner_index;
  bool valid;
};

Entry entries[ENTRY_COUNT];
IssuedPrefetch issued[MAP_COUNT];
uint64_t operate_count;

inline int entry_index(uint64_t ip) {
  uint64_t h = ip ^ (ip >> 17) ^ (ip >> 31);
  return static_cast<int>(h % ENTRY_COUNT);
}

inline IssuedPrefetch &issued_slot(uint64_t line) {
  return issued[line % MAP_COUNT];
}

void record_useful(uint64_t line) {
  IssuedPrefetch &p = issued_slot(line);
  if (!p.valid || p.line != line || operate_count - p.stamp > RECENT_WINDOW)
    return;

  const int idx = p.owner_index;
  if (idx >= 0 && idx < ENTRY_COUNT) {
    Entry &owner = entries[idx];
    if (owner.valid && owner.tag == p.owner_tag && owner.useful_window < 32)
      ++owner.useful_window;
  }
  p.valid = false;
}

bool was_recently_issued(uint64_t line) {
  IssuedPrefetch &p = issued_slot(line);
  return p.valid && p.line == line && operate_count - p.stamp <= RECENT_WINDOW;
}

void record_issued(uint64_t line, int owner_index, uint64_t owner_tag) {
  IssuedPrefetch &p = issued_slot(line);
  p.line = line;
  p.owner_tag = owner_tag;
  p.owner_index = static_cast<uint16_t>(owner_index);
  p.stamp = operate_count;
  p.valid = true;

  Entry &owner = entries[owner_index];
  if (owner.issued_window < 32)
    ++owner.issued_window;

  if (owner.issued_window == 32) {
    if (owner.useful_window * 4 < owner.issued_window) {
      if (owner.degree > MIN_DEGREE)
        --owner.degree;
    } else if (owner.useful_window * 2 >= owner.issued_window) {
      if (owner.degree < MAX_DEGREE)
        ++owner.degree;
    }
    owner.issued_window = 0;
    owner.useful_window = 0;
  }
}
}  // namespace

void pf_init() {
  memset(entries, 0, sizeof(entries));
  memset(issued, 0, sizeof(issued));
  operate_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_count;

  const uint64_t line = addr >> 6;
  if (useful_prefetch)
    record_useful(line);
  else {
    IssuedPrefetch &p = issued_slot(line);
    if (p.valid && p.line == line)
      p.valid = false;
  }

  const int idx = entry_index(ip);
  Entry &e = entries[idx];
  if (!e.valid || e.tag != ip) {
    e = {};
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    e.degree = 3;
    return;
  }

  const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (delta != 0) {
    if (delta == e.stride) {
      if (e.confidence < 3)
        ++e.confidence;
      if ((line >> 6) != (e.last_line >> 6))
        e.crossed_page = true;
    } else {
      e.stride = delta;
      e.confidence = 1;
      e.crossed_page = false;
    }

    if (e.confidence >= 2 && e.stride != 0) {
      for (int d = 1; d <= e.degree; ++d) {
        const int64_t predicted = static_cast<int64_t>(line) + e.stride * d;
        if (predicted < 0)
          break;
        const uint64_t pf_line = static_cast<uint64_t>(predicted);
        if ((pf_line >> 6) != (line >> 6) && !e.crossed_page)
          break;
        if (was_recently_issued(pf_line))
          continue;

        const int fill_l1 = (d <= 2) ? 1 : 0;
        if (prefetch_line(pf_line << 6, fill_l1))
          record_issued(pf_line, idx, ip);
      }
    }
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    IssuedPrefetch &p = issued_slot(evicted_line);
    if (p.valid && p.line == evicted_line)
      p.valid = false;
  }
  (void)addr;
}