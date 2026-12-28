#include "pf_api.h"

namespace {
#define HANDOFF_THRESHOLD 2

constexpr int PAGE_ENTRIES = 128;
constexpr int DEMAND_TAGS = 1024;
constexpr int MAX_ISSUES_PER_LOAD = 2;

struct PageEntry {
  uint64_t tag;
  bool valid;
  uint8_t handoff[64];      // A possible store-origin line not yet consumed by a load.
  uint8_t prefetch_state[64]; // 0 none, 1 in flight, 2 installed.
  uint8_t prefetch_timer[64];
  uint8_t cooldown[64];
};

struct OffsetStats {
  uint8_t success;
  uint8_t failure;
  uint8_t pref_useful;
  uint8_t pref_wasted;
};

struct DemandTag {
  uint64_t line;
  bool valid;
};

PageEntry pages[PAGE_ENTRIES];
OffsetStats stats[64];
DemandTag demand_tags[DEMAND_TAGS];

uint64_t mix_page(uint64_t page) {
  page ^= page >> 23;
  page *= 0x2127599bf4325c37ULL;
  page ^= page >> 47;
  return page;
}

PageEntry *lookup_page(uint64_t page, bool create) {
  PageEntry &entry = pages[mix_page(page) % PAGE_ENTRIES];
  if (entry.valid && entry.tag == page) return &entry;
  if (!create) return nullptr;
  memset(&entry, 0, sizeof(entry));
  entry.tag = page;
  entry.valid = true;
  return &entry;
}

void sat_inc(uint8_t &v) {
  if (v < 31) ++v;
}

void note_unconsumed(uint64_t line) {
  PageEntry *p = lookup_page(line >> 6, false);
  if (!p) return;
  const unsigned off = static_cast<unsigned>(line & 63);
  if (p->handoff[off]) {
    sat_inc(stats[off].failure);
    p->handoff[off] = 0;
  }
  if (p->prefetch_state[off] == 2) {
    sat_inc(stats[off].pref_wasted);
    p->prefetch_state[off] = 0;
    p->prefetch_timer[off] = 0;
  }
}

bool eligible(unsigned off) {
  const OffsetStats &s = stats[off];
  if (s.success < HANDOFF_THRESHOLD || s.success < s.failure) return false;
  // Permit initial exploration, but suppress offsets with repeated wasted fills.
  return s.pref_wasted <= static_cast<unsigned>(s.pref_useful) + 1;
}
}

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(stats, 0, sizeof(stats));
  memset(demand_tags, 0, sizeof(demand_tags));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  const uint64_t line = addr >> 6;
  const uint64_t page_num = line >> 6;
  const unsigned off = static_cast<unsigned>(line & 63);
  PageEntry *p = lookup_page(page_num, true);

  if (!cache_hit) {
    DemandTag &d = demand_tags[line % DEMAND_TAGS];
    d.line = line;
    d.valid = true;
  }

  // Consume evidence when a load reaches a line previously identified as
  // store-origin. Useful-prefetch feedback is recorded independently.
  if (p->handoff[off]) {
    sat_inc(stats[off].success);
    p->handoff[off] = 0;
  }
  if (useful_prefetch) sat_inc(stats[off].pref_useful);
  if (cache_hit || useful_prefetch) {
    p->prefetch_state[off] = 0;
    p->prefetch_timer[off] = 0;
  }

  for (unsigned i = 0; i < 64; ++i) {
    if (p->cooldown[i]) --p->cooldown[i];
    if (p->prefetch_state[i] == 1) {
      if (p->prefetch_timer[i]) --p->prefetch_timer[i];
      if (!p->prefetch_timer[i]) p->prefetch_state[i] = 0;
    }
  }

  // Select the best learned, currently store-origin candidates in this page.
  // This decision is evaluated on every load; only pending handoffs are issued.
  for (int issued = 0; issued < MAX_ISSUES_PER_LOAD; ++issued) {
    int best = -1;
    int best_score = -1;
    for (unsigned i = 0; i < 64; ++i) {
      if (i == off || !p->handoff[i] || p->prefetch_state[i] || p->cooldown[i]) continue;
      if (!eligible(i)) continue;
      const int score = 2 * static_cast<int>(stats[i].success) - static_cast<int>(stats[i].failure);
      if (score > best_score) { best_score = score; best = static_cast<int>(i); }
    }
    if (best < 0) break;
    const uint64_t target_line = (page_num << 6) | static_cast<unsigned>(best);
    if (prefetch_line(target_line << 6, 1)) {
      p->prefetch_state[best] = 1;
      p->prefetch_timer[best] = 16;
    } else {
      // A short retry delay prevents repeated attempts when the queue is full
      // or the line is already present/in flight.
      p->cooldown[best] = 8;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const unsigned off = static_cast<unsigned>(line & 63);

  if (evicted_addr != 0) note_unconsumed(evicted_addr >> 6);

  DemandTag &d = demand_tags[line % DEMAND_TAGS];
  const bool was_demand_load = d.valid && d.line == line;
  if (was_demand_load) d.valid = false;

  PageEntry *p = lookup_page(line >> 6, true);
  if (prefetch) {
    p->prefetch_state[off] = 2;
    p->prefetch_timer[off] = 0;
    return;
  }

  // A non-prefetch fill with no matching load request is the available
  // store-origin signal (the API does not expose the store PC or fill type).
  if (!was_demand_load) {
    if (p->handoff[off]) sat_inc(stats[off].failure);
    p->handoff[off] = 1;
  }
  p->prefetch_state[off] = 0;
  p->prefetch_timer[off] = 0;
}