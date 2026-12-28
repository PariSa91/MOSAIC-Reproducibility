#include "pf_api.h"

namespace {
static const unsigned MIN_OBS = 4;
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

struct Transition {
  uint16_t count[64];
  uint16_t total;
  uint32_t stamp;
  uint8_t previous_offset;
  uint8_t last_offset;
  uint8_t pressure_class;
  uint8_t valid;
};

PageState pages[PAGE_ENTRIES];
// Exact recent-offset contexts, partitioned by pressure class and bucketed for lookup.
Transition transitions[96];
uint8_t set_pressure[64];
L2Track l2_track[L2_TRACK_ENTRIES];
uint32_t page_clock;
uint32_t transition_clock;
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

Transition* find_transition(int cls, unsigned a, unsigned b, bool create) {
  const unsigned hash = (a * 13u + b * 7u + (a ^ b) * 3u) & 15u;
  const unsigned base = (static_cast<unsigned>(cls) * 16u + hash) * 2u;
  Transition* victim = &transitions[base];
  for (unsigned i = 0; i < 2; ++i) {
    Transition* t = &transitions[base + i];
    if (t->valid && t->pressure_class == cls &&
        t->previous_offset == a && t->last_offset == b) {
      t->stamp = ++transition_clock;
      return t;
    }
    if (!t->valid) victim = t;
    else if (victim->valid && t->stamp < victim->stamp) victim = t;
  }
  if (!create) return nullptr;
  memset(victim, 0, sizeof(*victim));
  victim->previous_offset = static_cast<uint8_t>(a);
  victim->last_offset = static_cast<uint8_t>(b);
  victim->pressure_class = static_cast<uint8_t>(cls);
  victim->valid = 1;
  victim->stamp = ++transition_clock;
  return victim;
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
  memset(transitions, 0, sizeof(transitions));
  transition_clock = 0;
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
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  PageState* p = find_page(page_tag, true);
  p->stamp = ++page_clock;

  const uint64_t current_bit = uint64_t(1) << offset;
  if (useful_prefetch) p->prefetched &= ~current_bit;
  if (p->demand_count[offset] < 3) ++p->demand_count[offset];

  if (p->history_valid) {
    const int cls = pressure_class(p);
    Transition* t = find_transition(cls, p->previous_offset, p->last_offset, true);
    if (t->total < 65535u) ++t->total;
    if (t->count[offset] < 65535u) ++t->count[offset];

    unsigned target = 64;
    unsigned best_count = 0;
    for (unsigned candidate = 0; candidate < 64; ++candidate) {
      if (candidate == offset) continue;
      if (t->count[candidate] > best_count) {
        best_count = t->count[candidate];
        target = candidate;
      }
    }

    // Require repeated observations and a dominant transition before issuing one target.
    if (target < 64 && t->total >= MIN_OBS &&
        best_count * 100u >= static_cast<unsigned>(t->total) * 70u) {
      const uint64_t bit = uint64_t(1) << target;
      if (((p->resident | p->pending_l1) & bit) == 0) {
        const uint64_t target_line = (page_tag << 6) | target;
        if (!recently_requested_l2(target_line)) {
          const int fill_l1 = (best_count >= 3 && cls < 2) ? 1 : 0;
          if (prefetch_line(target_line << 6, fill_l1) != 0) {
            if (fill_l1) p->pending_l1 |= bit;
            else remember_l2_request(target_line);
          }
        }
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