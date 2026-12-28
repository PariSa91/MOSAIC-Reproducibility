#include "pf_api.h"

namespace {
static const int MIN_SUPPORT = 2;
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
// Exact recent-offset contexts prevent unrelated page roles from sharing support.
static const int CONTEXT_ENTRIES = 128;
struct Template {
  uint32_t stamp;
  uint8_t previous_offset;
  uint8_t last_offset;
  uint8_t valid;
  uint8_t support[64];
};
Template templates[CONTEXT_ENTRIES];
uint8_t set_pressure[64];
L2Track l2_track[L2_TRACK_ENTRIES];
uint32_t page_clock;
uint32_t load_clock;
uint32_t nonprefetch_fills;
uint32_t template_clock;

Template* find_template(unsigned previous, unsigned last, bool create) {
  Template* victim = &templates[0];
  for (int i = 0; i < CONTEXT_ENTRIES; ++i) {
    Template* t = &templates[i];
    if (t->valid && t->previous_offset == previous && t->last_offset == last) {
      t->stamp = ++template_clock;
      return t;
    }
    if (!t->valid) victim = t;
    else if (victim->valid && t->stamp < victim->stamp) victim = t;
  }
  if (!create) return nullptr;
  memset(victim, 0, sizeof(*victim));
  victim->previous_offset = static_cast<uint8_t>(previous);
  victim->last_offset = static_cast<uint8_t>(last);
  victim->valid = 1;
  victim->stamp = ++template_clock;
  return victim;
}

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
  template_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  PageState* p = find_page(page_tag, true);
  p->stamp = ++page_clock;

  const uint64_t current_bit = uint64_t(1) << offset;
  if (useful_prefetch) p->prefetched &= ~current_bit;
  if (p->demand_count[offset] < 3) ++p->demand_count[offset];

  int cls = 0;
  if (p->history_valid) {
    cls = pressure_class(p);
    Template* model = find_template(p->previous_offset, p->last_offset, true);
    uint8_t& observed_support = model->support[offset];
    if (observed_support < 3) ++observed_support;

    struct Candidate { unsigned offset; unsigned support; } candidates[64];
    unsigned n = 0;
    for (unsigned target = 0; target < 64; ++target) {
      if (target == offset) continue;
      const unsigned support = model->support[target];
      if (support < static_cast<unsigned>(MIN_SUPPORT)) continue;
      // Require stronger evidence before predicting an offset unseen on this page.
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

    // Exact contexts are more selective; issue only their strongest eligible role.
    for (unsigned i = 0; i < n; ++i) {
      const unsigned target = candidates[i].offset;
      const uint64_t bit = uint64_t(1) << target;
      if ((p->resident | p->pending_l1) & bit) continue;
      const uint64_t target_line = (page_tag << 6) | target;
      if (recently_requested_l2(target_line)) continue;

      const bool strong_l1 = candidates[i].support >= 3 && cls < 2;
      const int fill_l1 = strong_l1 ? 1 : 0;
      if (prefetch_line(target_line << 6, fill_l1) == 0) continue;
      if (fill_l1) p->pending_l1 |= bit;
      else remember_l2_request(target_line);
      break;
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