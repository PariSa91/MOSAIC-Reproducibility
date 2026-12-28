#include "pf_api.h"

namespace {
static const int MIN_SUPPORT = 2;
static const int DOMINANCE_MARGIN = 2;
static const int TEMPLATE_DECAY_PERIOD = 16384;
static const int PAGE_ENTRIES = 128;
static const int PAGE_BUCKETS = 32;
static const int WAYS_PER_BUCKET = PAGE_ENTRIES / PAGE_BUCKETS;
static const int L2_TRACK_ENTRIES = 256;

struct PageState {
  uint64_t tag;
  uint64_t resident;
  uint64_t pending_l1;
  uint64_t prefetched;
  uint32_t stamp;
  uint8_t demand_count[64];
  uint8_t previous_offset;
  uint8_t last_offset;
  uint8_t history_valid;
  uint8_t valid;
};

struct L2Track {
  uint64_t line;
  uint32_t tick;
  uint8_t valid;
};

PageState pages[PAGE_ENTRIES];
// [pressure class][hashed recent-offset context][target offset]
uint8_t templates[3][64][64];
uint8_t set_pressure[64];
L2Track l2_track[L2_TRACK_ENTRIES];
uint32_t page_clock;
uint32_t load_clock;
uint32_t nonprefetch_fills;

int page_bucket(uint64_t page_tag) {
  return static_cast<int>((page_tag ^ (page_tag >> 7) ^ (page_tag >> 17)) % PAGE_BUCKETS);
}

PageState* find_page(uint64_t page_tag, bool create) {
  int base = page_bucket(page_tag) * WAYS_PER_BUCKET;
  PageState* victim = &pages[base];
  for (int w = 0; w < WAYS_PER_BUCKET; ++w) {
    PageState* p = &pages[base + w];
    if (p->valid && p->tag == page_tag) return p;
    if (!p->valid) victim = p;
    else if (victim->valid && p->stamp < victim->stamp) victim = p;
  }
  if (!create) return nullptr;
  memset(victim, 0, sizeof(*victim));
  victim->tag = page_tag;
  victim->valid = 1;
  victim->stamp = ++page_clock;
  return victim;
}

void age_set_pressure() {
  for (int s = 0; s < 64; ++s) {
    if (set_pressure[s] != 0) --set_pressure[s];
  }
}

int pressure_class(const PageState* p) {
  if (!p->history_valid) return 0;
  const unsigned a = set_pressure[p->previous_offset & 63];
  const unsigned b = set_pressure[p->last_offset & 63];
  const unsigned avg = (a + b) >> 1;
  if (avg < 3) return 0;
  if (avg < 8) return 1;
  return 2;
}

int context_index(const PageState* p) {
  // A compact hash of the two most recent offsets; templates are shared by all pages and PCs.
  const unsigned a = p->previous_offset;
  const unsigned b = p->last_offset;
  return static_cast<int>((a * 13u + b * 7u + (a ^ b) * 3u) & 63u);
}

bool recently_requested_l2(uint64_t line) {
  L2Track& t = l2_track[line & (L2_TRACK_ENTRIES - 1)];
  if (t.valid && t.line == line && static_cast<uint32_t>(load_clock - t.tick) < 96u)
    return true;
  return false;
}

void remember_l2_request(uint64_t line) {
  L2Track& t = l2_track[line & (L2_TRACK_ENTRIES - 1)];
  t.line = line;
  t.tick = load_clock;
  t.valid = 1;
}

void age_unused_prefetch(PageState* p, unsigned offset) {
  const uint64_t bit = uint64_t(1) << offset;
  if (p->prefetched & bit) {
    p->prefetched &= ~bit;
    if (p->demand_count[offset] != 0) --p->demand_count[offset];
  }
}
}

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(templates, 0, sizeof(templates));
  memset(set_pressure, 0, sizeof(set_pressure));
  memset(l2_track, 0, sizeof(l2_track));
  page_clock = 0;
  load_clock = 0;
  nonprefetch_fills = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  ++load_clock;
  if ((load_clock & (TEMPLATE_DECAY_PERIOD - 1)) == 0) {
    for (int c = 0; c < 3; ++c)
      for (int x = 0; x < 64; ++x)
        for (int t = 0; t < 64; ++t)
          if (templates[c][x][t] != 0) --templates[c][x][t];
  }
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  PageState* p = find_page(page_tag, true);
  p->stamp = ++page_clock;

  const uint64_t current_bit = uint64_t(1) << offset;
  if (useful_prefetch) p->prefetched &= ~current_bit;
  if (p->demand_count[offset] < 3) ++p->demand_count[offset];

  int cls = 0;
  int ctx = 0;
  if (p->history_valid) {
    cls = pressure_class(p);
    ctx = context_index(p);
    const unsigned pressure_avg = (set_pressure[p->previous_offset] + set_pressure[p->last_offset]) >> 1;
    // Avoid reinforcing spatial associations during sustained, extreme set turnover.
    if (pressure_avg < 14) {
      uint8_t& support = templates[cls][ctx][offset];
      if (support < 15) ++support;
    }

    struct Candidate { unsigned offset; unsigned support; } candidates[64];
    unsigned n = 0;
    for (unsigned target = 0; target < 64; ++target) {
      if (target == offset) continue;
      const unsigned support = templates[cls][ctx][target];
      if (support < static_cast<unsigned>(MIN_SUPPORT)) continue;
      // A new page needs stronger shared evidence; a locally observed offset needs less.
      if (p->demand_count[target] == 0 && support < 3) continue;
      candidates[n++] = {target, support};
    }
    for (unsigned i = 0; i < n; ++i) {
      for (unsigned j = i + 1; j < n; ++j) {
        if (candidates[j].support > candidates[i].support) {
          Candidate tmp = candidates[i]; candidates[i] = candidates[j]; candidates[j] = tmp;
        }
      }
    }

    Candidate best = {0, 0}, runner_up = {0, 0};
    bool have_best = false, have_runner_up = false;
    for (unsigned i = 0; i < n; ++i) {
      const unsigned target = candidates[i].offset;
      const uint64_t bit = uint64_t(1) << target;
      if ((p->resident | p->pending_l1) & bit) continue;
      const uint64_t target_line = (page_tag << 6) | target;
      if (recently_requested_l2(target_line)) continue;
      if (!have_best) {
        best = candidates[i];
        have_best = true;
      } else {
        runner_up = candidates[i];
        have_runner_up = true;
        break;
      }
    }

    if (have_best && (!have_runner_up ||
        best.support >= runner_up.support + DOMINANCE_MARGIN)) {
      const unsigned target = best.offset;
      const uint64_t bit = uint64_t(1) << target;
      const uint64_t target_line = (page_tag << 6) | target;
      const bool strong_l1 = best.support >= 3 && cls < 2;
      const int fill_l1 = strong_l1 ? 1 : 0;
      if (prefetch_line(target_line << 6, fill_l1) != 0) {
        if (fill_l1) p->pending_l1 |= bit;
        else remember_l2_request(target_line);
      }
    }
  }

  if (p->history_valid) {
    p->previous_offset = p->last_offset;
    p->last_offset = static_cast<uint8_t>(offset);
  } else {
    p->previous_offset = static_cast<uint8_t>(offset);
    p->last_offset = static_cast<uint8_t>(offset);
    p->history_valid = 1;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  PageState* p = find_page(page_tag, true);
  p->stamp = ++page_clock;
  const uint64_t bit = uint64_t(1) << offset;
  p->resident |= bit;
  p->pending_l1 &= ~bit;
  if (prefetch) p->prefetched |= bit;
  else p->prefetched &= ~bit;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    PageState* old = find_page(evicted_line >> 6, false);
    if (old) {
      const unsigned old_offset = static_cast<unsigned>(evicted_line & 63u);
      const uint64_t old_bit = uint64_t(1) << old_offset;
      age_unused_prefetch(old, old_offset);
      old->resident &= ~old_bit;
      old->pending_l1 &= ~old_bit;
    }
  }

  if (!prefetch) {
    const unsigned destination_set = static_cast<unsigned>(line & 63u);
    if (set_pressure[destination_set] < 15) ++set_pressure[destination_set];
    if (evicted_addr != 0) {
      const unsigned evicted_set = static_cast<unsigned>((evicted_addr >> 6) & 63u);
      if (set_pressure[evicted_set] < 15) ++set_pressure[evicted_set];
    }
    ++nonprefetch_fills;
    if ((nonprefetch_fills & 63u) == 0) age_set_pressure();
  }
}