#include "pf_api.h"

namespace {
#define VISIT_GAP 128
#define MIN_STAGE_OBS 4
#define MIN_TARGET_RATE 30

const int PAGE_BUCKETS = 16;
const int PAGE_WAYS = 4;
const int PAGE_ENTRIES = PAGE_BUCKETS * PAGE_WAYS;
const int MAX_STAGE = 15;
const int REQ_SETS = 32;
const int REQ_WAYS = 4;
const int REQ_ENTRIES = REQ_SETS * REQ_WAYS;

struct PageState {
  uint64_t tag;
  uint32_t last_seen;
  uint64_t touched;
  uint8_t first_stage[64];
  uint8_t issued_stage[64];
  uint32_t stage_tick[MAX_STAGE + 1];
  uint32_t stamp;
  uint8_t stage;
  uint8_t valid;
};

struct Cell {
  uint8_t opportunities;
  uint8_t later_uses;
  uint16_t lead_sum;
  uint8_t lead_samples;
  uint8_t timely_uses;
  uint8_t late_uses;
};

struct Request {
  uint64_t line;
  uint64_t page_tag;
  uint32_t issue_tick;
  uint32_t fill_tick;
  uint8_t stage;
  uint8_t offset;
  uint8_t filled;
  uint8_t valid;
};

PageState pages[PAGE_ENTRIES];
Cell model[MAX_STAGE + 1][64];
Request requests[REQ_ENTRIES];
uint32_t page_stamp;
uint32_t load_tick;
uint8_t arrival_estimate;

int page_bucket(uint64_t tag) {
  return static_cast<int>((tag ^ (tag >> 7) ^ (tag >> 19)) & (PAGE_BUCKETS - 1));
}

PageState* find_page(uint64_t tag, bool create) {
  const int base = page_bucket(tag) * PAGE_WAYS;
  PageState* victim = &pages[base];
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageState* p = &pages[base + w];
    if (p->valid && p->tag == tag) return p;
    if (!p->valid) {
      victim = p;
      break;
    }
    if (victim->valid && p->stamp < victim->stamp) victim = p;
  }
  if (!create) return nullptr;
  memset(victim, 0, sizeof(*victim));
  victim->valid = 1;
  victim->tag = tag;
  victim->stamp = ++page_stamp;
  return victim;
}

Request* find_request(uint64_t line, bool create) {
  const unsigned h = static_cast<unsigned>((line ^ (line >> 11) ^ (line >> 23)) & (REQ_SETS - 1));
  const int base = static_cast<int>(h) * REQ_WAYS;
  Request* victim = &requests[base];
  for (int w = 0; w < REQ_WAYS; ++w) {
    Request* r = &requests[base + w];
    if (r->valid && r->line == line) return r;
    if (!r->valid) {
      victim = r;
      break;
    }
    if (victim->valid && r->issue_tick < victim->issue_tick) victim = r;
  }
  if (!create) return nullptr;
  memset(victim, 0, sizeof(*victim));
  victim->line = line;
  victim->valid = 1;
  return victim;
}

void sat_inc(uint8_t& value, uint8_t limit = 63) {
  if (value < limit) ++value;
}

void add_lead(Cell& c, uint32_t lead) {
  if (lead > 255) lead = 255;
  if (c.lead_samples < 255) {
    c.lead_sum = static_cast<uint16_t>(c.lead_sum + lead);
    ++c.lead_samples;
  } else {
    // Once the sample count saturates, retain a slowly adapting average.
    const uint32_t avg = c.lead_sum / 255u;
    const uint32_t next = (avg * 7u + lead) / 8u;
    c.lead_sum = static_cast<uint16_t>(next * 255u);
  }
}

void finish_visit(PageState* p) {
  if (!p || !p->valid || p->stage == 0) return;

  for (unsigned target = 0; target < 64; ++target) {
    const unsigned first = p->first_stage[target];
    for (unsigned s = 1; s <= p->stage; ++s) {
      if (first == 0 || first > s) sat_inc(model[s][target].opportunities);
    }
    const unsigned issued = p->issued_stage[target];
    if (issued != 0 && first == 0) sat_inc(model[issued][target].late_uses);
  }

  // Do not attribute a later visit's demand to a prediction from this visit.
  for (int i = 0; i < REQ_ENTRIES; ++i) {
    if (requests[i].valid && requests[i].page_tag == p->tag) requests[i].valid = 0;
  }

  memset(p->first_stage, 0, sizeof(p->first_stage));
  memset(p->issued_stage, 0, sizeof(p->issued_stage));
  memset(p->stage_tick, 0, sizeof(p->stage_tick));
  p->touched = 0;
  p->stage = 0;
}

void record_target_demand(uint64_t line) {
  Request* r = find_request(line, false);
  if (!r) return;
  Cell& c = model[r->stage][r->offset];
  if (r->filled && r->fill_tick <= load_tick) sat_inc(c.timely_uses);
  else sat_inc(c.late_uses);
  r->valid = 0;
}

void learn_first_touch(PageState* p, unsigned offset) {
  const uint64_t bit = uint64_t(1) << offset;
  if (p->touched & bit) return;

  unsigned next_stage = static_cast<unsigned>(p->stage) + 1;
  if (next_stage > MAX_STAGE) next_stage = MAX_STAGE;
  p->stage = static_cast<uint8_t>(next_stage);
  p->touched |= bit;
  p->first_stage[offset] = p->stage;
  if (p->stage_tick[p->stage] == 0) p->stage_tick[p->stage] = load_tick;

  // A first touch at stage s is positive evidence for every earlier stage.
  for (unsigned s = 1; s < p->stage; ++s) {
    Cell& c = model[s][offset];
    sat_inc(c.later_uses);
    const uint32_t then = p->stage_tick[s];
    add_lead(c, then == 0 ? 0 : load_tick - then);
  }
}
}

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(model, 0, sizeof(model));
  memset(requests, 0, sizeof(requests));
  page_stamp = 0;
  load_tick = 0;
  arrival_estimate = 3;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  ++load_tick;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  PageState* p = find_page(page_tag, true);

  if (p->stage != 0 && static_cast<uint32_t>(load_tick - p->last_seen) > VISIT_GAP)
    finish_visit(p);
  p->last_seen = load_tick;
  p->stamp = ++page_stamp;

  record_target_demand(line);
  learn_first_touch(p, offset);
  p->issued_stage[offset] = 0;

  const unsigned stage = p->stage;
  if (stage == 0) return;

  int best_target = -1;
  unsigned best_score = 0;
  for (unsigned target = 0; target < 64; ++target) {
    if (p->touched & (uint64_t(1) << target)) continue;
    if (p->issued_stage[target] != 0) continue;

    const Cell& c = model[stage][target];
    if (c.opportunities < MIN_STAGE_OBS || c.lead_samples == 0) continue;
    const unsigned rate = (100u * c.later_uses) / c.opportunities;
    if (rate < MIN_TARGET_RATE) continue;
    const unsigned avg_lead = c.lead_sum / c.lead_samples;
    if (avg_lead < arrival_estimate) continue;
    if (static_cast<unsigned>(c.timely_uses) + c.late_uses >= 3 &&
        c.timely_uses * 2u < c.late_uses) continue;

    const unsigned score = rate * (avg_lead < 255 ? avg_lead + 1 : 256);
    if (best_target < 0 || score > best_score) {
      best_target = static_cast<int>(target);
      best_score = score;
    }
  }

  if (best_target >= 0) {
    const unsigned target = static_cast<unsigned>(best_target);
    const uint64_t target_line = (page_tag << 6) | target;
    if (prefetch_line(target_line << 6, 1) != 0) {
      p->issued_stage[target] = static_cast<uint8_t>(stage);
      Request* r = find_request(target_line, true);
      r->line = target_line;
      r->page_tag = page_tag;
      r->issue_tick = load_tick;
      r->fill_tick = 0;
      r->stage = static_cast<uint8_t>(stage);
      r->offset = static_cast<uint8_t>(target);
      r->filled = 0;
      r->valid = 1;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)evicted_addr;
  const uint64_t line = addr >> 6;
  Request* r = find_request(line, false);
  if (!r) return;

  if (!prefetch) {
    r->valid = 0;
    return;
  }

  uint32_t delay = load_tick - r->issue_tick;
  if (delay == 0) delay = 1;
  if (delay > 255) delay = 255;
  arrival_estimate = static_cast<uint8_t>((7u * arrival_estimate + delay + 4u) / 8u);
  if (arrival_estimate == 0) arrival_estimate = 1;
  r->fill_tick = load_tick;
  r->filled = 1;
}