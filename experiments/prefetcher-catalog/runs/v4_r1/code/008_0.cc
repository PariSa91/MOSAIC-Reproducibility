#include "pf_api.h"

namespace {
static const int REQUEST_COOLDOWN = 48;
static const int PAGE_ENTRIES = 256;
static const int PAGE_BUCKETS = 64;
static const int PAGE_WAYS = PAGE_ENTRIES / PAGE_BUCKETS;
static const int REQUEST_ENTRIES = 1024;

struct PageState {
  uint64_t tag;
  uint64_t seen;
  uint64_t repeated;
  uint64_t resident;
  uint64_t pending;
  uint32_t stamp;
  uint8_t valid;
};

struct RequestState {
  uint64_t line;
  uint32_t tick;
  uint8_t valid;
  uint8_t filled;
  uint8_t prefetched;
  uint8_t used;
  uint8_t late;
};

PageState pages[PAGE_ENTRIES];
RequestState requests[REQUEST_ENTRIES];
int8_t set_score[64];
int8_t offset_score[64];
uint8_t offset_support[64];
uint32_t page_clock;
uint32_t load_clock;

int page_bucket(uint64_t tag) {
  return static_cast<int>((tag ^ (tag >> 9) ^ (tag >> 19)) & (PAGE_BUCKETS - 1));
}

PageState* find_page(uint64_t tag, bool create) {
  const int base = page_bucket(tag) * PAGE_WAYS;
  PageState* victim = nullptr;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageState* p = &pages[base + w];
    if (p->valid && p->tag == tag) return p;
    if (!p->valid) {
      if (victim == nullptr) victim = p;
    } else if (victim == nullptr || (victim->valid && p->stamp < victim->stamp)) {
      victim = p;
    }
  }
  if (!create || victim == nullptr) return nullptr;
  memset(victim, 0, sizeof(*victim));
  victim->tag = tag;
  victim->valid = 1;
  victim->stamp = ++page_clock;
  return victim;
}

int request_index(uint64_t line) {
  return static_cast<int>((line ^ (line >> 11) ^ (line >> 23)) & (REQUEST_ENTRIES - 1));
}

RequestState* find_request(uint64_t line) {
  RequestState& r = requests[request_index(line)];
  return (r.valid && r.line == line) ? &r : nullptr;
}

RequestState* record_request(uint64_t line) {
  RequestState& r = requests[request_index(line)];
  if (!r.valid || r.line != line) {
    memset(&r, 0, sizeof(r));
    r.valid = 1;
    r.line = line;
  }
  return &r;
}

int clamp_score(int value) {
  if (value < -4) return -4;
  if (value > 3) return 3;
  return value;
}

void penalize_line(uint64_t line) {
  const unsigned offset = static_cast<unsigned>(line & 63u);
  set_score[offset] = static_cast<int8_t>(clamp_score(set_score[offset] - 1));
  offset_score[offset] = static_cast<int8_t>(clamp_score(offset_score[offset] - 1));
}

void reward_line(uint64_t line) {
  const unsigned offset = static_cast<unsigned>(line & 63u);
  set_score[offset] = static_cast<int8_t>(clamp_score(set_score[offset] + 1));
  offset_score[offset] = static_cast<int8_t>(clamp_score(offset_score[offset] + 1));
}

bool recently_requested(uint64_t line) {
  RequestState* r = find_request(line);
  return r != nullptr && static_cast<uint32_t>(load_clock - r->tick) < REQUEST_COOLDOWN;
}

void decay_scores() {
  for (int i = 0; i < 64; ++i) {
    if (set_score[i] > 0) --set_score[i];
    else if (set_score[i] < 0) ++set_score[i];
    if (offset_score[i] > 0) --offset_score[i];
    else if (offset_score[i] < 0) ++offset_score[i];
  }
}
}

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(requests, 0, sizeof(requests));
  memset(set_score, 0, sizeof(set_score));
  memset(offset_score, 0, sizeof(offset_score));
  memset(offset_support, 0, sizeof(offset_support));
  page_clock = 0;
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_clock;
  if ((load_clock & 8191u) == 0) decay_scores();

  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  const uint64_t bit = uint64_t(1) << offset;
  PageState* p = find_page(page_tag, true);
  p->stamp = ++page_clock;

  RequestState* req = find_request(line);
  if (useful_prefetch) {
    reward_line(line);
    if (req != nullptr) req->used = 1;
  } else if (!cache_hit && req != nullptr && !req->filled && !req->late &&
             static_cast<uint32_t>(load_clock - req->tick) < REQUEST_COOLDOWN) {
    penalize_line(line);
    req->late = 1;
  }

  if (cache_hit) p->resident |= bit;

  if (p->seen & bit) {
    if (!(p->repeated & bit)) {
      p->repeated |= bit;
      if (offset_support[offset] < 15) ++offset_support[offset];
    }
  } else {
    p->seen |= bit;
  }

  struct Candidate { unsigned offset; int rank; } best[2];
  best[0] = {64u, -100000};
  best[1] = {64u, -100000};
  for (unsigned target = 0; target < 64; ++target) {
    const uint64_t target_bit = uint64_t(1) << target;
    if (target == offset || !(p->repeated & target_bit) || (p->resident & target_bit) ||
        (p->pending & target_bit) || offset_support[target] == 0 || offset_score[target] < 0)
      continue;
    const int rank = static_cast<int>(offset_support[target]) * 4 + offset_score[target] * 2 + set_score[target];
    if (rank > best[0].rank) {
      best[1] = best[0];
      best[0] = {target, rank};
    } else if (rank > best[1].rank) {
      best[1] = {target, rank};
    }
  }

  for (int i = 0; i < 2; ++i) {
    if (best[i].offset >= 64) continue;
    const unsigned target = best[i].offset;
    const uint64_t target_line = (page_tag << 6) | target;
    const uint64_t target_bit = uint64_t(1) << target;
    if ((p->resident & target_bit) || (p->pending & target_bit) || recently_requested(target_line)) continue;

    int fill_l1 = 0;
    if (offset_support[target] >= 1 && offset_score[target] >= 0 && set_score[target] >= 0) {
      fill_l1 = 1;
    } else if (offset_score[target] <= 0 || set_score[target] >= 0 || offset_support[target] < 2) {
      continue;
    }
    // The second L1 candidate requires stronger evidence to limit bandwidth and pollution.
    if (i == 1 && (fill_l1 == 0 || offset_support[target] < 3 || offset_score[target] < 1 || set_score[target] < 1))
      continue;

    if (prefetch_line(target_line << 6, fill_l1) != 0) {
      RequestState* r = record_request(target_line);
      r->tick = load_clock;
      r->filled = 0;
      r->prefetched = 0;
      r->used = 0;
      r->late = 0;
      p->pending |= target_bit;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  const uint64_t bit = uint64_t(1) << offset;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    PageState* old_page = find_page(old_line >> 6, false);
    if (old_page != nullptr) old_page->resident &= ~(uint64_t(1) << (old_line & 63u));
    RequestState* old_req = find_request(old_line);
    if (old_req != nullptr && old_req->prefetched && !old_req->used) {
      penalize_line(old_line);
      old_req->prefetched = 0;
    }
  }

  PageState* p = find_page(page_tag, true);
  p->stamp = ++page_clock;
  p->resident |= bit;
  p->pending &= ~bit;

  RequestState* r = find_request(line);
  if (prefetch) {
    if (r == nullptr) r = record_request(line);
    r->filled = 1;
    r->prefetched = 1;
    r->used = 0;
  } else if (r != nullptr) {
    r->filled = 1;
    r->prefetched = 0;
  }
}