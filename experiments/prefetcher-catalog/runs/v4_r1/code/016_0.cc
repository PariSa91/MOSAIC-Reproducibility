#include "pf_api.h"

namespace {
// Behavioral admission threshold; changing it affects the L1 survival boundary.
static const int CHURN_ADMIT_LIMIT = 7;
static const int MIN_SURVIVAL_SAMPLES = 3;
static const unsigned PAGE_BUCKETS = 128;
static const unsigned PAGE_WAYS = 2;
static const unsigned PAGE_COUNT = PAGE_BUCKETS * PAGE_WAYS;
static const unsigned TRACK_COUNT = 512;

struct Page {
  uint64_t tag;
  uint64_t footprint;
  uint64_t resident;
  uint64_t pending_l1;
  uint32_t stamp;
  uint8_t valid;
};

// State 1 means an L1 prefetch is in flight or resident; state 2 is L2-only.
struct Request {
  uint64_t line;
  uint32_t tick;
  uint8_t state;
  uint8_t cls;
  uint8_t valid;
  uint8_t pad;
};

struct Outcome {
  uint8_t support;
  uint8_t useful;
  uint8_t unused;
  uint8_t late;
};

Page pages[PAGE_COUNT];
Request requests[TRACK_COUNT];
Outcome outcomes[3][64];
uint8_t churn[64];
uint32_t page_clock;
uint32_t load_clock;
uint32_t nonprefill_fills;

int page_bucket(uint64_t tag) {
  return static_cast<int>((tag ^ (tag >> 11) ^ (tag >> 23)) % PAGE_BUCKETS);
}

Page* find_page(uint64_t tag, bool create) {
  const int base = page_bucket(tag) * static_cast<int>(PAGE_WAYS);
  Page* victim = &pages[base];
  for (unsigned w = 0; w < PAGE_WAYS; ++w) {
    Page* p = &pages[base + static_cast<int>(w)];
    if (p->valid && p->tag == tag) return p;
    if (!p->valid) victim = p;
    else if (victim->valid && p->stamp < victim->stamp) victim = p;
  }
  if (!create) return nullptr;
  memset(victim, 0, sizeof(*victim));
  victim->tag = tag;
  victim->valid = 1;
  victim->stamp = ++page_clock;
  return victim;
}

int churn_class(unsigned set) {
  const unsigned c = churn[set & 63u];
  if (c <= 2) return 0;
  if (c <= 7) return 1;
  return 2;
}

void add_sat(uint8_t& value, unsigned amount = 1) {
  const unsigned n = static_cast<unsigned>(value) + amount;
  value = static_cast<uint8_t>(n > 31 ? 31 : n);
}

Request* find_request(uint64_t line) {
  Request& r = requests[line & (TRACK_COUNT - 1)];
  if (!r.valid || r.line != line) return nullptr;
  return &r;
}

void clear_request(Request& r, bool charge_unused) {
  if (!r.valid) return;
  if (charge_unused && r.state == 1) add_sat(outcomes[r.cls][r.line & 63u].unused);
  Page* p = find_page(r.line >> 6, false);
  if (p) p->pending_l1 &= ~(uint64_t(1) << (r.line & 63u));
  r.valid = 0;
}

void decay_churn() {
  for (unsigned s = 0; s < 64; ++s) {
    if (churn[s]) --churn[s];
  }
}
}

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(requests, 0, sizeof(requests));
  memset(outcomes, 0, sizeof(outcomes));
  memset(churn, 0, sizeof(churn));
  page_clock = 0;
  load_clock = 0;
  nonprefill_fills = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  const uint64_t bit = uint64_t(1) << offset;
  const uint64_t page_tag = line >> 6;

  // Retire feedback for a requested line when its demand arrives.
  Request* used = find_request(line);
  if (used) {
    Outcome& o = outcomes[used->cls][offset];
    const uint32_t age = load_clock - used->tick;
    if (useful_prefetch) add_sat(o.useful);
    else if (used->state == 2 && age >= 3) add_sat(o.useful);
    else if (used->state == 1 && age < 3) add_sat(o.late);
    else if (used->state == 1) add_sat(o.unused);
    Page* old_page = find_page(page_tag, false);
    if (old_page) old_page->pending_l1 &= ~bit;
    used->valid = 0;
  }

  Page* p = find_page(page_tag, true);
  p->stamp = ++page_clock;
  p->footprint |= bit;
  Outcome& observed = outcomes[churn_class(offset)][offset];
  add_sat(observed.support);

  // A stale request must not suppress a target forever if its fill callback
  // was absent (notably for an L2-only request).
  for (unsigned i = 0; i < TRACK_COUNT; ++i) {
    Request& r = requests[i];
    if (r.valid && static_cast<uint32_t>(load_clock - r.tick) > 512u)
      clear_request(r, true);
  }

  int best_offset = -1;
  int best_score = -100000;
  int best_cls = 0;
  int best_fill_l1 = 0;
  for (unsigned target = 0; target < 64; ++target) {
    const uint64_t target_bit = uint64_t(1) << target;
    if (target == offset || !(p->footprint & target_bit) || (p->resident & target_bit)) continue;
    if (p->pending_l1 & target_bit) continue;
    const uint64_t target_line = (page_tag << 6) | target;
    if (find_request(target_line)) continue;

    const int cls = churn_class(target);
    const Outcome& o = outcomes[cls][target];
    const unsigned samples = static_cast<unsigned>(o.useful) + o.unused + o.late;
    if (o.support < 3) continue;
    if (samples >= MIN_SURVIVAL_SAMPLES &&
        static_cast<unsigned>(o.useful) * 2u < static_cast<unsigned>(o.unused) + o.late)
      continue;

    const bool calm_enough = churn[target] <= CHURN_ADMIT_LIMIT && cls < 2;
    int fill_l1 = calm_enough;
    if (!calm_enough) {
      // L2-only admission is reserved for repeatedly observed, positive targets.
      if (o.support < 8 || o.useful == 0 || o.useful <= o.unused + o.late) continue;
      fill_l1 = 0;
    }
    const int score = static_cast<int>(o.support) + 5 * static_cast<int>(o.useful)
                    - 6 * static_cast<int>(o.unused) - 5 * static_cast<int>(o.late)
                    - static_cast<int>(churn[target]);
    if (score > best_score) {
      best_score = score;
      best_offset = static_cast<int>(target);
      best_cls = cls;
      best_fill_l1 = fill_l1;
    }
  }

  if (best_offset >= 0) {
    const uint64_t target_line = (page_tag << 6) | static_cast<unsigned>(best_offset);
    if (prefetch_line(target_line << 6, best_fill_l1) != 0) {
      Request& r = requests[target_line & (TRACK_COUNT - 1)];
      if (r.valid) clear_request(r, true);
      r.line = target_line;
      r.tick = load_clock;
      r.state = best_fill_l1 ? 1 : 2;
      r.cls = static_cast<uint8_t>(best_cls);
      r.valid = 1;
      if (best_fill_l1) p->pending_l1 |= uint64_t(1) << best_offset;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  const uint64_t line = addr >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  Page* p = find_page(line >> 6, true);
  p->stamp = ++page_clock;
  p->resident |= uint64_t(1) << offset;
  if (prefetch) p->footprint |= uint64_t(1) << offset;

  if (prefetch) {
    Request* r = find_request(line);
    if (r) r->state = 1;
  }

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const unsigned evicted_offset = static_cast<unsigned>(evicted_line & 63u);
    Page* old = find_page(evicted_line >> 6, false);
    if (old) {
      const uint64_t old_bit = uint64_t(1) << evicted_offset;
      old->resident &= ~old_bit;
      old->pending_l1 &= ~old_bit;
    }
    Request* r = find_request(evicted_line);
    if (r) clear_request(*r, true);
    if (set >= 0 && set < 64 && churn[set] < 15) ++churn[set];
  }

  if (!prefetch) {
    const unsigned destination_set = static_cast<unsigned>(set >= 0 && set < 64 ? set : (line & 63u));
    if (churn[destination_set] < 15) ++churn[destination_set];
    ++nonprefill_fills;
    if ((nonprefill_fills & 63u) == 0) decay_churn();
  }
}