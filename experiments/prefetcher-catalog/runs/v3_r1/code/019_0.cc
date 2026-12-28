#include "pf_api.h"

namespace {
constexpr uint32_t PAGE_ENTRIES = 1024;
constexpr uint32_t RECENT_ENTRIES = 512;
constexpr uint32_t ATTR_ENTRIES = 256;
constexpr uint32_t CLASS_COUNT = 4;
constexpr uint32_t PRESSURE_COUNT = 4;

struct PageEntry {
  uint64_t page;
  uint64_t footprint;
  uint8_t valid;
};

struct RecentEntry {
  uint64_t line;
  uint32_t last_demand;
  uint32_t last_issue;
  uint8_t valid;
};

struct PendingEntry {
  uint64_t line;
  uint8_t placement_class;
  uint8_t valid;
};

struct AttributionEntry {
  uint64_t target;
  uint64_t victim;
  uint8_t placement_class;
  uint8_t active;
  uint8_t victim_returned;
};

struct OutcomeCount {
  uint16_t benefit;
  uint16_t harm;
};

PageEntry page_table[PAGE_ENTRIES];
RecentEntry recent_table[RECENT_ENTRIES];
PendingEntry pending_table[RECENT_ENTRIES];
AttributionEntry attribution_table[ATTR_ENTRIES];
uint8_t cooccur[64][64];
uint8_t anchor_pages[64];
OutcomeCount outcomes[PRESSURE_COUNT][CLASS_COUNT];
uint32_t set_last_fill[64];
uint16_t set_fill_rate[64];
uint32_t demand_clock;

uint32_t hash32(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}

uint8_t placement_class(uint32_t pressure, uint32_t reuse) {
  return static_cast<uint8_t>(pressure * CLASS_COUNT + reuse);
}

void record_outcome(uint8_t cls, bool harm) {
  const uint32_t pressure = cls / CLASS_COUNT;
  const uint32_t reuse = cls % CLASS_COUNT;
  OutcomeCount &o = outcomes[pressure][reuse];
  if (static_cast<uint32_t>(o.benefit) + o.harm >= 240) {
    o.benefit >>= 1;
    o.harm >>= 1;
  }
  if (harm) {
    if (o.harm != 65535) ++o.harm;
  } else {
    if (o.benefit != 65535) ++o.benefit;
  }
}

void train_footprint(uint64_t footprint) {
  for (uint32_t a = 0; a < 64; ++a) {
    if ((footprint & (uint64_t(1) << a)) == 0) continue;
    if (anchor_pages[a] != 255) ++anchor_pages[a];
    for (uint32_t t = 0; t < 64; ++t) {
      if (t == a || (footprint & (uint64_t(1) << t)) == 0) continue;
      uint8_t &count = cooccur[a][t];
      if (count != 255) ++count;
    }
  }
}

void note_page_offset(uint64_t page, uint32_t offset) {
  PageEntry &e = page_table[hash32(page) & (PAGE_ENTRIES - 1)];
  if (!e.valid || e.page != page) {
    if (e.valid) train_footprint(e.footprint);
    e.page = page;
    e.footprint = 0;
    e.valid = 1;
  }
  e.footprint |= uint64_t(1) << offset;
}

uint32_t pressure_class(uint32_t set) {
  const uint16_t rate = set_fill_rate[set & 63u];
  if (rate >= 8) return 3;
  if (rate >= 4) return 2;
  if (rate >= 2) return 1;
  return 0;
}

void update_set_pressure(uint32_t set) {
  set &= 63u;
  const uint32_t now = demand_clock;
  uint32_t sample = 0;
  if (set_last_fill[set] != 0) {
    const uint32_t delta = now - set_last_fill[set];
    if (delta <= 64) sample = std::min<uint32_t>(16, 64 / std::max<uint32_t>(1, delta));
  } else {
    sample = 1;
  }
  set_fill_rate[set] = static_cast<uint16_t>((7u * set_fill_rate[set] + sample + 4u) / 8u);
  set_last_fill[set] = now;
}

bool line_recent(uint64_t line, uint32_t now) {
  RecentEntry &r = recent_table[hash32(line) & (RECENT_ENTRIES - 1)];
  if (!r.valid || r.line != line) return false;
  const bool demanded = r.last_demand != 0 && (now - r.last_demand) < 128;
  const bool issued = r.last_issue != 0 && (now - r.last_issue) < 32;
  return demanded || issued;
}

void note_demand(uint64_t line, uint32_t now) {
  RecentEntry &r = recent_table[hash32(line) & (RECENT_ENTRIES - 1)];
  if (!r.valid || r.line != line) {
    r.line = line;
    r.last_demand = 0;
    r.last_issue = 0;
    r.valid = 1;
  }
  r.last_demand = now;
}

void note_issue(uint64_t line, uint32_t now) {
  RecentEntry &r = recent_table[hash32(line) & (RECENT_ENTRIES - 1)];
  if (!r.valid || r.line != line) {
    r.line = line;
    r.last_demand = 0;
    r.last_issue = 0;
    r.valid = 1;
  }
  r.last_issue = now;
}

uint8_t choose_candidate(uint64_t page, uint32_t anchor, uint64_t footprint,
                         uint32_t &reuse_class, uint32_t &support_out) {
  const uint32_t total = anchor_pages[anchor];
  uint32_t best = 64;
  uint32_t best_support = 0;
  uint32_t best_ratio = 0;
  for (uint32_t target = 0; target < 64; ++target) {
    if (target == anchor || (footprint & (uint64_t(1) << target)) != 0) continue;
    const uint32_t support = cooccur[anchor][target];
    if (support < 2 || total < 2) continue;
    const uint32_t ratio = (support * 100u) / total;
    if (ratio < 25) continue;
    if (support > best_support || (support == best_support && ratio > best_ratio)) {
      best = target;
      best_support = support;
      best_ratio = ratio;
    }
  }
  (void)page;
  if (best == 64) return 255;
  reuse_class = best_ratio >= 90 ? 3 : (best_ratio >= 70 ? 2 : (best_ratio >= 45 ? 1 : 0));
  support_out = best_support;
  return static_cast<uint8_t>(best);
}

bool use_l1(uint8_t cls) {
  const uint32_t pressure = cls / CLASS_COUNT;
  const uint32_t reuse = cls % CLASS_COUNT;
  const OutcomeCount &o = outcomes[pressure][reuse];
  const uint32_t samples = static_cast<uint32_t>(o.benefit) + o.harm;
  // Unknown classes start with L1 placement. Once evidence accumulates,
  // route to L2 if victim-return harm is a substantial fraction of outcomes.
  return samples < 8 || static_cast<uint32_t>(o.harm) * 5u < samples * 2u;
}

void resolve_target(uint64_t line, bool useful) {
  AttributionEntry &a = attribution_table[hash32(line) & (ATTR_ENTRIES - 1)];
  if (!a.active || a.target != line) return;
  if (useful && !a.victim_returned) record_outcome(a.placement_class, false);
  a.active = 0;
}

void observe_victim_demand(uint64_t line) {
  for (uint32_t i = 0; i < ATTR_ENTRIES; ++i) {
    AttributionEntry &a = attribution_table[i];
    if (a.active && !a.victim_returned && a.victim != 0 && a.victim == line) {
      a.victim_returned = 1;
      record_outcome(a.placement_class, true);
    }
  }
}

void choose_and_issue(uint64_t line, uint64_t current_footprint) {
  const uint32_t page_offset = static_cast<uint32_t>(line & 63u);
  const uint64_t page = line >> 6;
  uint32_t reuse = 0;
  uint32_t support = 0;
  const uint8_t target_offset = choose_candidate(page, page_offset,
                                                 current_footprint, reuse, support);
  (void)support;
  if (target_offset == 255) return;

  const uint64_t target = (page << 6) | target_offset;
  if (line_recent(target, demand_clock)) return;

  const uint32_t set = static_cast<uint32_t>(target & 63u);
  const uint8_t cls = placement_class(pressure_class(set), reuse);
  const int fill_l1 = use_l1(cls) ? 1 : 0;
  if (prefetch_line(target << 6, fill_l1) == 0) return;

  note_issue(target, demand_clock);
  if (fill_l1) {
    PendingEntry &p = pending_table[hash32(target) & (RECENT_ENTRIES - 1)];
    p.line = target;
    p.placement_class = cls;
    p.valid = 1;
  }
}
} // namespace

void pf_init() {
  memset(page_table, 0, sizeof(page_table));
  memset(recent_table, 0, sizeof(recent_table));
  memset(pending_table, 0, sizeof(pending_table));
  memset(attribution_table, 0, sizeof(attribution_table));
  memset(cooccur, 0, sizeof(cooccur));
  memset(anchor_pages, 0, sizeof(anchor_pages));
  memset(outcomes, 0, sizeof(outcomes));
  memset(set_last_fill, 0, sizeof(set_last_fill));
  memset(set_fill_rate, 0, sizeof(set_fill_rate));
  demand_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  ++demand_clock;
  const uint64_t line = addr >> 6;

  observe_victim_demand(line);
  resolve_target(line, useful_prefetch != 0);
  note_demand(line, demand_clock);

  const uint64_t page = line >> 6;
  const uint32_t offset = static_cast<uint32_t>(line & 63u);
  PageEntry &e = page_table[hash32(page) & (PAGE_ENTRIES - 1)];
  if (e.valid && e.page == page) {
    const uint64_t before = e.footprint;
    choose_and_issue(line, before);
  }
  note_page_offset(page, offset);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)way;
  update_set_pressure(static_cast<uint32_t>(set));

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    AttributionEntry &old = attribution_table[hash32(evicted_line) & (ATTR_ENTRIES - 1)];
    if (old.active && old.target == evicted_line) old.active = 0;
  }

  if (!prefetch) return;
  const uint64_t target = addr >> 6;
  PendingEntry &p = pending_table[hash32(target) & (RECENT_ENTRIES - 1)];
  if (!p.valid || p.line != target) return;

  AttributionEntry &a = attribution_table[hash32(target) & (ATTR_ENTRIES - 1)];
  a.target = target;
  a.victim = evicted_addr == 0 ? 0 : (evicted_addr >> 6);
  a.placement_class = p.placement_class;
  a.victim_returned = 0;
  a.active = 1;
  p.valid = 0;
}