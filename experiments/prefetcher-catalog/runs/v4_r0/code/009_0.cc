#include "pf_api.h"

namespace {
constexpr int PC_COUNT = 192;
constexpr int CATALOG_SIZE = 8;
constexpr int L1_SETS = 64;
constexpr int L1_WAYS = 12;
constexpr int EVENT_COUNT = 512;
constexpr int DISPLACED_COUNT = 256;
static const int L1_PRESSURE_MARGIN = 5;

static const int CONTEXT_MIN = 2;

struct CatalogEntry {
  uint8_t offset;
  uint8_t observations;
  uint8_t issued;
  uint8_t useful;
  uint8_t bad;
  uint8_t context_trigger;
  uint8_t context;
};
struct PcEntry {
  uint64_t tag;
  uint8_t valid;
  CatalogEntry catalog[CATALOG_SIZE];
  uint64_t last_page;
  uint8_t last_offset;
  uint8_t last_valid;
};
struct SetStats {
  uint8_t misses;
  uint8_t useful;
  uint8_t waste;
  uint8_t returned;
};
struct Event {
  uint64_t line;
  uint32_t age;
  uint16_t pc_index;
  uint8_t catalog_index;
  uint8_t state; // 0 empty, 1 pending, 2 filled in L1, 3 used
};
struct Displaced {
  uint64_t line;
  uint8_t set;
  uint8_t valid;
};

PcEntry pc_table[PC_COUNT];
SetStats set_stats[L1_SETS];
uint64_t resident[L1_SETS * L1_WAYS]; // line+1; zero means empty
Event events[EVENT_COUNT];
Displaced displaced[DISPLACED_COUNT];
uint32_t load_clock;
uint32_t decay_clock;

inline uint32_t event_hash(uint64_t line) {
  line ^= line >> 17;
  line ^= line >> 9;
  return static_cast<uint32_t>(line) & (EVENT_COUNT - 1);
}
inline uint32_t displaced_hash(uint64_t line) {
  line ^= line >> 13;
  line ^= line >> 7;
  return static_cast<uint32_t>(line) & (DISPLACED_COUNT - 1);
}
inline void sat_inc(uint8_t &v) {
  if (v != 255) ++v;
}

int find_event(uint64_t line) {
  Event &e = events[event_hash(line)];
  if (e.state == 0 || e.line != line) return -1;
  if (e.state == 1 && static_cast<uint32_t>(load_clock - e.age) > 256) {
    e.state = 0;
    return -1;
  }
  return static_cast<int>(event_hash(line));
}

bool is_resident(uint64_t line) {
  const int set = static_cast<int>(line & (L1_SETS - 1));
  const uint64_t encoded = line + 1;
  const int base = set * L1_WAYS;
  for (int w = 0; w < L1_WAYS; ++w)
    if (resident[base + w] == encoded) return true;
  return false;
}

void decay_state() {
  for (int s = 0; s < L1_SETS; ++s) {
    set_stats[s].misses >>= 1;
    set_stats[s].useful >>= 1;
    set_stats[s].waste >>= 1;
    set_stats[s].returned >>= 1;
  }
  for (int p = 0; p < PC_COUNT; ++p) {
    if (!pc_table[p].valid) continue;
    for (int c = 0; c < CATALOG_SIZE; ++c) {
      CatalogEntry &e = pc_table[p].catalog[c];
      e.observations >>= 1;
      e.issued >>= 1;
      e.useful >>= 1;
      e.bad >>= 1;
    }
  }
}

int observe_offset(PcEntry &p, uint8_t offset, uint8_t trigger, bool has_trigger) {
  int chosen = -1;
  int replacement = 0;
  uint8_t least = 255;
  for (int i = 0; i < CATALOG_SIZE; ++i) {
    CatalogEntry &e = p.catalog[i];
    if (e.observations != 0 && e.offset == offset) {
      chosen = i;
      break;
    }
    if (e.observations == 0) {
      if (chosen < 0) chosen = i;
    } else if (e.observations < least) {
      least = e.observations;
      replacement = i;
    }
  }
  if (chosen < 0) {
    chosen = replacement;
    p.catalog[chosen] = CatalogEntry{};
    p.catalog[chosen].offset = offset;
  } else if (p.catalog[chosen].observations == 0) {
    p.catalog[chosen].offset = offset;
  }
  CatalogEntry &e = p.catalog[chosen];
  sat_inc(e.observations);
  if (has_trigger) {
    if (e.context == 0 || e.context_trigger != trigger) {
      e.context_trigger = trigger;
      e.context = 0;
    }
    sat_inc(e.context);
  }
  return chosen;
}

void record_displaced(uint64_t line, int set) {
  Displaced &d = displaced[displaced_hash(line)];
  d.line = line;
  d.set = static_cast<uint8_t>(set);
  d.valid = 1;
}

void note_demand_return(uint64_t line) {
  Displaced &d = displaced[displaced_hash(line)];
  if (d.valid && d.line == line) {
    sat_inc(set_stats[d.set].returned);
    d.valid = 0;
  }
}

void note_useful(uint64_t line) {
  sat_inc(set_stats[line & (L1_SETS - 1)].useful);
  const int ei = find_event(line);
  if (ei < 0) return;
  Event &e = events[ei];
  if (e.state != 2) return;
  e.state = 3;
  if (e.pc_index < PC_COUNT && e.catalog_index < CATALOG_SIZE) {
    CatalogEntry &c = pc_table[e.pc_index].catalog[e.catalog_index];
    sat_inc(c.useful);
  }
}

int local_pressure(int set) {
  const SetStats &s = set_stats[set];
  return static_cast<int>(s.misses / 4) + 3 * static_cast<int>(s.waste) +
         4 * static_cast<int>(s.returned);
}

} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(set_stats, 0, sizeof(set_stats));
  memset(resident, 0, sizeof(resident));
  memset(events, 0, sizeof(events));
  memset(displaced, 0, sizeof(displaced));
  load_clock = 0;
  decay_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++load_clock;
  if (++decay_clock >= 512) {
    decay_clock = 0;
    decay_state();
  }

  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & (L1_SETS - 1));
  if (!cache_hit) sat_inc(set_stats[set].misses);
  if (useful_prefetch) note_useful(line);
  note_demand_return(line);

  const uint32_t pidx = static_cast<uint32_t>(ip % PC_COUNT);
  PcEntry &p = pc_table[pidx];
  if (!p.valid || p.tag != ip) {
    memset(&p, 0, sizeof(p));
    p.valid = 1;
    p.tag = ip;
  }

  const uint8_t offset = static_cast<uint8_t>(line & 63);
  const uint64_t page_base = line & ~uint64_t(63);
  const uint64_t page_id = line >> 6;
  const bool same_page_context = p.last_valid && p.last_page == page_id;
  const uint8_t trigger_offset = p.last_offset;
  observe_offset(p, offset, trigger_offset, same_page_context);
  p.last_page = page_id;
  p.last_offset = offset;
  p.last_valid = 1;
  const int pressure = local_pressure(set);

  // Consider only targets actually observed for this PC in its recurring context.
  // No address-delta extrapolation or adjacent-line generation is used.
  for (int issued_here = 0; issued_here < 2; ++issued_here) {
    int best = -1;
    int best_score = -1;
    for (int i = 0; i < CATALOG_SIZE; ++i) {
      CatalogEntry &c = p.catalog[i];
      if (c.observations < 2 || c.offset == offset ||
          c.context < CONTEXT_MIN || c.context_trigger != offset) continue;
      if (c.issued >= 4 && c.bad >= static_cast<uint8_t>(c.useful + 3)) continue;
      const uint64_t target = page_base + c.offset;
      if (is_resident(target)) continue;
      const int ei = find_event(target);
      if (ei >= 0) continue;
      int score = 3 * static_cast<int>(c.observations);
      score += c.issued ? (12 * static_cast<int>(c.useful)) / (c.issued + 1) : 4;
      score -= 2 * static_cast<int>(c.bad);
      if (score > best_score) {
        best_score = score;
        best = i;
      }
    }
    if (best < 0) break;

    CatalogEntry &c = p.catalog[best];
    int confidence = 3 * static_cast<int>(c.observations);
    if (confidence > 30) confidence = 30;
    confidence += c.issued ? (12 * static_cast<int>(c.useful)) / (c.issued + 1) : 4;
    const int penalty = c.bad < 4 ? 2 * static_cast<int>(c.bad) : 8;
    confidence -= penalty;
    if (confidence < 1) confidence = 1;

    const uint64_t target = page_base + c.offset;
    const int fill_l1 = confidence >= pressure + L1_PRESSURE_MARGIN;
    if (prefetch_line(target << 6, fill_l1) == 0) break;

    Event &e = events[event_hash(target)];
    e.line = target;
    e.age = load_clock;
    e.pc_index = static_cast<uint16_t>(pidx);
    e.catalog_index = static_cast<uint8_t>(best);
    e.state = 1;
    if (fill_l1) sat_inc(c.issued);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set >= 0 && set < L1_SETS && way >= 0 && way < L1_WAYS) {
    const int slot = set * L1_WAYS + way;
    if (evicted_addr != 0) {
      const uint64_t old_line = evicted_addr >> 6;
      if (resident[slot] == old_line + 1 || resident[slot] == 0)
        resident[slot] = 0;
    }
    resident[slot] = line + 1;
  }

  if (prefetch) {
    const int ei = find_event(line);
    if (ei >= 0) {
      events[ei].state = 2;
      events[ei].age = load_clock;
    } else {
      Event &e = events[event_hash(line)];
      e.line = line;
      e.age = load_clock;
      e.pc_index = 0xffff;
      e.catalog_index = 0xff;
      e.state = 2;
    }
    if (evicted_addr != 0) record_displaced(evicted_addr >> 6, set);
  }

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int ei = find_event(old_line);
    if (ei >= 0 && events[ei].state == 2) {
      sat_inc(set_stats[set].waste);
      Event &e = events[ei];
      if (e.pc_index < PC_COUNT && e.catalog_index < CATALOG_SIZE)
        sat_inc(pc_table[e.pc_index].catalog[e.catalog_index].bad);
      e.state = 0;
    } else if (ei >= 0 && events[ei].state == 3) {
      events[ei].state = 0;
    }
  }
}