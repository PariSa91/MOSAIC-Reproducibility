#include "pf_api.h"

#define TIMING_WINDOW 48

namespace {
constexpr int PC_COUNT = 96;
constexpr int CATALOG_SIZE = 8;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int SHADOW_DEPTH = 8;
constexpr int HISTORY_SIZE = 512;
constexpr int REQUEST_SIZE = 256;
constexpr int VICTIM_SIZE = 128;

struct CatalogEntry {
  uint8_t offset;
  uint8_t observations;
  uint8_t issued;
  uint8_t useful;
  uint8_t bad;
};
struct PcEntry {
  uint64_t tag;
  uint8_t valid;
  CatalogEntry catalog[CATALOG_SIZE];
};
struct LineHistory {
  uint64_t line;
  uint32_t last;
  uint16_t interval;
  uint16_t spread;
  uint8_t samples;
  uint8_t valid;
};
struct Request {
  uint64_t line;
  uint32_t age;
  uint8_t pc_index;
  uint8_t catalog_index;
  uint8_t state; // 0 empty, 1 accepted/in flight, 2 filled in L1
};
struct Victim {
  uint64_t line;
  uint32_t age;
  uint8_t set;
  uint8_t valid;
};
struct SetStats {
  uint8_t misses;
  uint8_t waste;
  uint8_t returned;
};

PcEntry pc_table[PC_COUNT];
LineHistory history[HISTORY_SIZE];
Request requests[REQUEST_SIZE];
Victim victims[VICTIM_SIZE];
SetStats set_stats[SETS];
uint64_t resident[SETS * WAYS];
uint64_t shadow[SETS][SHADOW_DEPTH];
uint32_t load_clock;
uint32_t decay_clock;

inline uint32_t mix32(uint64_t x) {
  x ^= x >> 17;
  x *= 0x9e3779b97f4a7c15ULL;
  x ^= x >> 29;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 32;
  return static_cast<uint32_t>(x);
}
inline uint32_t hist_index(uint64_t line) { return mix32(line) & (HISTORY_SIZE - 1); }
inline uint32_t request_index(uint64_t line) { return mix32(line ^ 0x517cc1b727220a95ULL) & (REQUEST_SIZE - 1); }
inline uint32_t victim_index(uint64_t line) { return mix32(line ^ 0x6a09e667f3bcc909ULL) & (VICTIM_SIZE - 1); }
inline void sat_inc(uint8_t &v) { if (v != 255) ++v; }

void decay_feedback() {
  for (int p = 0; p < PC_COUNT; ++p) {
    if (!pc_table[p].valid) continue;
    for (int i = 0; i < CATALOG_SIZE; ++i) {
      CatalogEntry &e = pc_table[p].catalog[i];
      e.issued >>= 1;
      e.useful >>= 1;
      e.bad >>= 1;
    }
  }
  for (int s = 0; s < SETS; ++s) {
    set_stats[s].misses >>= 1;
    set_stats[s].waste >>= 1;
    set_stats[s].returned >>= 1;
  }
}

int find_request(uint64_t line) {
  Request &r = requests[request_index(line)];
  if (r.state == 0 || r.line != line) return -1;
  if (static_cast<uint32_t>(load_clock - r.age) > 2048) {
    r.state = 0;
    return -1;
  }
  return static_cast<int>(request_index(line));
}

bool is_resident(uint64_t line) {
  const int set = static_cast<int>(line & (SETS - 1));
  const uint64_t encoded = line + 1;
  const int base = set * WAYS;
  for (int w = 0; w < WAYS; ++w)
    if (resident[base + w] == encoded) return true;
  return false;
}

bool shadow_contains(uint64_t line, int set) {
  for (int i = 0; i < SHADOW_DEPTH; ++i)
    if (shadow[set][i] == line + 1) return true;
  return false;
}

void shadow_touch(uint64_t line, int set) {
  const uint64_t encoded = line + 1;
  int found = -1;
  for (int i = 0; i < SHADOW_DEPTH; ++i) {
    if (shadow[set][i] == encoded) { found = i; break; }
  }
  if (found < 0) found = SHADOW_DEPTH - 1;
  for (int i = found; i > 0; --i) shadow[set][i] = shadow[set][i - 1];
  shadow[set][0] = encoded;
}

int observe_offset(PcEntry &p, uint8_t offset) {
  int empty = -1, weakest = 0;
  for (int i = 0; i < CATALOG_SIZE; ++i) {
    CatalogEntry &e = p.catalog[i];
    if (e.observations && e.offset == offset) {
      sat_inc(e.observations);
      return i;
    }
    if (!e.observations) empty = i;
    else if (!p.catalog[weakest].observations || e.observations < p.catalog[weakest].observations)
      weakest = i;
  }
  const int slot = empty >= 0 ? empty : weakest;
  p.catalog[slot] = CatalogEntry{};
  p.catalog[slot].offset = offset;
  p.catalog[slot].observations = 1;
  return slot;
}

void note_demand(uint64_t line) {
  LineHistory &h = history[hist_index(line)];
  if (h.valid && h.line == line) {
    uint32_t gap = load_clock - h.last;
    if (gap > 0) {
      if (gap > 65535) gap = 65535;
      if (!h.interval) {
        h.interval = static_cast<uint16_t>(gap);
      } else {
        const uint32_t err = gap > h.interval ? gap - h.interval : h.interval - gap;
        h.spread = static_cast<uint16_t>((3u * h.spread + err) / 4u);
        h.interval = static_cast<uint16_t>((3u * h.interval + gap) / 4u);
      }
      if (h.samples != 255) ++h.samples;
    }
  } else {
    h.line = line;
    h.interval = 0;
    h.spread = 0;
    h.samples = 0;
    h.valid = 1;
  }
  h.last = load_clock;
}

int timing_adjustment(uint64_t target) {
  const LineHistory &h = history[hist_index(target)];
  if (!h.valid || h.line != target || h.interval == 0) return -2;
  if (h.samples < 2) return -6;
  const uint32_t period = h.interval;
  if (h.spread > period / 3u + 1u) return -8;
  const uint32_t elapsed = load_clock - h.last;
  const uint32_t rem = period - (elapsed % period);
  if (rem <= static_cast<uint32_t>(TIMING_WINDOW)) return 14;
  if (rem <= static_cast<uint32_t>(2 * TIMING_WINDOW)) return 5;
  return -9;
}

void note_useful(uint64_t line) {
  const int ri = find_request(line);
  if (ri < 0) return;
  Request &r = requests[ri];
  if (r.state == 2 && r.pc_index < PC_COUNT && r.catalog_index < CATALOG_SIZE)
    sat_inc(pc_table[r.pc_index].catalog[r.catalog_index].useful);
  r.state = 0;
}

void note_victim_return(uint64_t line) {
  Victim &v = victims[victim_index(line)];
  if (v.valid && v.line == line && static_cast<uint32_t>(load_clock - v.age) < 4096) {
    sat_inc(set_stats[v.set].returned);
    v.valid = 0;
  }
}

int set_penalty(int set) {
  const SetStats &s = set_stats[set];
  int penalty = static_cast<int>(s.misses) / 8 + 2 * static_cast<int>(s.waste) +
                3 * static_cast<int>(s.returned);
  if (shadow[set][SHADOW_DEPTH - 1] != 0) penalty += 2;
  return penalty > 18 ? 18 : penalty;
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(history, 0, sizeof(history));
  memset(requests, 0, sizeof(requests));
  memset(victims, 0, sizeof(victims));
  memset(set_stats, 0, sizeof(set_stats));
  memset(resident, 0, sizeof(resident));
  memset(shadow, 0, sizeof(shadow));
  load_clock = 0;
  decay_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++load_clock;
  if (++decay_clock >= 1024) {
    decay_clock = 0;
    decay_feedback();
  }

  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & (SETS - 1));
  if (!cache_hit) sat_inc(set_stats[set].misses);
  if (useful_prefetch) note_useful(line);
  note_victim_return(line);
  note_demand(line);
  shadow_touch(line, set);

  const uint32_t pidx = mix32(ip) % PC_COUNT;
  PcEntry &p = pc_table[pidx];
  if (!p.valid || p.tag != ip) {
    memset(&p, 0, sizeof(p));
    p.tag = ip;
    p.valid = 1;
  }
  const uint8_t offset = static_cast<uint8_t>(line & 63);
  observe_offset(p, offset);
  const uint64_t page_base = line & ~uint64_t(63);

  int best = -1;
  int best_score = -100000;
  uint64_t best_target = 0;
  for (int i = 0; i < CATALOG_SIZE; ++i) {
    const CatalogEntry &e = p.catalog[i];
    if (e.observations < 2 || e.offset == offset) continue;
    const uint64_t target = page_base + e.offset;
    if (is_resident(target) || find_request(target) >= 0) continue;

    int score = 4 * (e.observations > 8 ? 8 : e.observations);
    score += timing_adjustment(target);
    score += e.issued ? (10 * static_cast<int>(e.useful)) / (e.issued + 1) : 3;
    score -= 3 * static_cast<int>(e.bad);
    score -= set_penalty(static_cast<int>(target & (SETS - 1)));
    // A recurrent target gets a strong timing bonus; the PC catalog still contributes
    // candidate evidence when line-specific recurrence has not yet been observed.
    if (e.issued >= 4 && e.bad > e.useful + 4) score -= 8;
    if (score > best_score) {
      best_score = score;
      best = i;
      best_target = target;
    }
  }

  // Evaluate every load; retain a low admission threshold so catalog evidence can
  // explore while timing and displacement feedback jointly rank the proposals.
  if (best >= 0 && best_score >= 1) {
    CatalogEntry &e = p.catalog[best];
    // Reserve L1 for stable, near-due recurrences; retain catalog exploration in L2.
    const int fill_l1 = timing_adjustment(best_target) >= 4;
    if (prefetch_line(best_target << 6, fill_l1) != 0) {
      Request &r = requests[request_index(best_target)];
      r.line = best_target;
      r.age = load_clock;
      r.pc_index = static_cast<uint8_t>(pidx);
      r.catalog_index = static_cast<uint8_t>(best);
      r.state = 1;
      sat_inc(e.issued);
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set >= 0 && set < SETS && way >= 0 && way < WAYS)
    resident[set * WAYS + way] = line + 1;

  if (prefetch) {
    const int ri = find_request(line);
    if (ri >= 0) requests[ri].state = 2;
    else {
      Request &r = requests[request_index(line)];
      r.line = line;
      r.age = load_clock;
      r.pc_index = 255;
      r.catalog_index = 255;
      r.state = 2;
    }

    if (evicted_addr != 0) {
      const uint64_t old_line = evicted_addr >> 6;
      const int victim_set = (set >= 0 && set < SETS) ? set : static_cast<int>(old_line & (SETS - 1));
      if (shadow_contains(old_line, victim_set)) {
        Victim &v = victims[victim_index(old_line)];
        v.line = old_line;
        v.age = load_clock;
        v.set = static_cast<uint8_t>(victim_set);
        v.valid = 1;
      }
    }
  } else {
    const int ri = find_request(line);
    if (ri >= 0) requests[ri].state = 0;
  }

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int ri = find_request(old_line);
    if (ri >= 0 && requests[ri].state == 2) {
      Request &r = requests[ri];
      if (r.pc_index < PC_COUNT && r.catalog_index < CATALOG_SIZE)
        sat_inc(pc_table[r.pc_index].catalog[r.catalog_index].bad);
      const int s = (set >= 0 && set < SETS) ? set : static_cast<int>(old_line & (SETS - 1));
      sat_inc(set_stats[s].waste);
      r.state = 0;
    }
  }
}