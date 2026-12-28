#include "pf_api.h"

namespace {
static const int PREFETCH_COOLDOWN = 48;
static const int PAIR_BUCKETS = 128;
static const int WAYS_PER_BUCKET = 4;
static const int PAIR_COUNT = PAIR_BUCKETS * WAYS_PER_BUCKET;
static const int HISTORY_SIZE = 16;
static const int REQUEST_HISTORY_SIZE = 256;
static const int TRACKED_PREFETCHES = 128;

struct PairEntry {
  uint64_t source_pc;
  uint64_t target_pc;
  uint64_t last_source_page;
  uint64_t last_event;
  uint32_t generation;
  int32_t page_delta;
  int32_t intercept[5];
  int confidence;
  int samples;
  unsigned char candidate_mask;
  bool valid;
};

struct HistoryEntry {
  uint64_t pc;
  uint64_t line;
  uint64_t event;
  bool valid;
};

struct RecentRequest {
  uint64_t line;
  uint64_t event;
  bool valid;
};

struct TrackedPrefetch {
  uint64_t line;
  int pair_index;
  uint32_t generation;
  unsigned char state; // 1: accepted, 2: filled in L1
  bool valid;
};

PairEntry pairs[PAIR_COUNT];
HistoryEntry history[HISTORY_SIZE];
RecentRequest recent_requests[REQUEST_HISTORY_SIZE];
TrackedPrefetch tracked[TRACKED_PREFETCHES];
uint64_t event_number;
uint32_t next_generation;
unsigned int history_cursor;
unsigned int request_cursor;
unsigned int tracked_cursor;

unsigned int source_bucket(uint64_t pc) {
  uint64_t x = pc ^ (pc >> 23) ^ (pc >> 41);
  x *= 0x9e3779b97f4a7c15ULL;
  return static_cast<unsigned int>((x >> 32) % PAIR_BUCKETS);
}

int find_or_allocate_pair(uint64_t source_pc, uint64_t target_pc) {
  unsigned int base = source_bucket(source_pc) * WAYS_PER_BUCKET;
  int empty = -1;
  int victim = static_cast<int>(base);
  for (int w = 0; w < WAYS_PER_BUCKET; ++w) {
    int idx = static_cast<int>(base) + w;
    PairEntry &e = pairs[idx];
    if (e.valid && e.source_pc == source_pc && e.target_pc == target_pc)
      return idx;
    if (!e.valid && empty < 0)
      empty = idx;
    if (pairs[idx].confidence < pairs[victim].confidence ||
        (pairs[idx].confidence == pairs[victim].confidence &&
         pairs[idx].last_event < pairs[victim].last_event))
      victim = idx;
  }
  int idx = empty >= 0 ? empty : victim;
  PairEntry &e = pairs[idx];
  memset(&e, 0, sizeof(e));
  e.valid = true;
  e.source_pc = source_pc;
  e.target_pc = target_pc;
  e.generation = ++next_generation;
  e.last_event = event_number;
  return idx;
}

void reward_pair(int idx, uint32_t generation, int amount) {
  if (idx < 0 || idx >= PAIR_COUNT)
    return;
  PairEntry &e = pairs[idx];
  if (!e.valid || e.generation != generation)
    return;
  e.confidence += amount;
  if (e.confidence < 0) e.confidence = 0;
  if (e.confidence > 15) e.confidence = 15;
}

void learn_relation(uint64_t source_pc, uint64_t source_line,
                    uint64_t target_pc, uint64_t target_line) {
  uint64_t source_page = source_line >> 6;
  uint64_t target_page = target_line >> 6;
  int64_t page_difference;
  if (target_page >= source_page) {
    uint64_t d = target_page - source_page;
    if (d > 4096) return;
    page_difference = static_cast<int64_t>(d);
  } else {
    uint64_t d = source_page - target_page;
    if (d > 4096) return;
    page_difference = -static_cast<int64_t>(d);
  }

  int idx = find_or_allocate_pair(source_pc, target_pc);
  PairEntry &e = pairs[idx];
  e.last_event = event_number;
  int x = static_cast<int>(source_line & 63ULL);
  int y = static_cast<int>(target_line & 63ULL);

  if (page_difference < -4096 || page_difference > 4096)
    return;

  if (e.samples == 0) {
    e.page_delta = static_cast<int32_t>(page_difference);
    e.last_source_page = source_page;
    e.candidate_mask = 0x1f;
    for (int s = -2; s <= 2; ++s)
      e.intercept[s + 2] = y - s * x;
    e.samples = 1;
    e.confidence = 1;
    return;
  }

  // Repeated samples from one source page do not establish cross-page validity.
  if (source_page == e.last_source_page)
    return;
  e.last_source_page = source_page;

  if (page_difference != e.page_delta) {
    e.page_delta = static_cast<int32_t>(page_difference);
    e.candidate_mask = 0x1f;
    for (int s = -2; s <= 2; ++s)
      e.intercept[s + 2] = y - s * x;
    e.samples = 1;
    e.confidence = 1;
    return;
  }

  unsigned char survivors = 0;
  for (int s = -2; s <= 2; ++s) {
    unsigned char bit = static_cast<unsigned char>(1u << (s + 2));
    if ((e.candidate_mask & bit) && y == e.intercept[s + 2] + s * x)
      survivors = static_cast<unsigned char>(survivors | bit);
  }
  if (survivors == 0) {
    e.candidate_mask = 0x1f;
    for (int s = -2; s <= 2; ++s)
      e.intercept[s + 2] = y - s * x;
    e.samples = 1;
    e.confidence = e.confidence > 1 ? e.confidence - 1 : 1;
    return;
  }

  e.candidate_mask = survivors;
  if (e.samples < 15) ++e.samples;
  if (e.confidence < 15) ++e.confidence;
}

bool line_recently_requested(uint64_t line) {
  for (int i = 0; i < REQUEST_HISTORY_SIZE; ++i) {
    const RecentRequest &r = recent_requests[i];
    if (r.valid && r.line == line && event_number >= r.event &&
        event_number - r.event <= static_cast<uint64_t>(PREFETCH_COOLDOWN))
      return true;
  }
  for (int i = 0; i < TRACKED_PREFETCHES; ++i)
    if (tracked[i].valid && tracked[i].line == line)
      return true;
  return false;
}

void remember_request(uint64_t line) {
  RecentRequest &r = recent_requests[request_cursor++ % REQUEST_HISTORY_SIZE];
  r.line = line;
  r.event = event_number;
  r.valid = true;
}

void remember_l1_prefetch(uint64_t line, int pair_index) {
  TrackedPrefetch &t = tracked[tracked_cursor++ % TRACKED_PREFETCHES];
  t.line = line;
  t.pair_index = pair_index;
  t.generation = pairs[pair_index].generation;
  t.state = 1;
  t.valid = true;
}

int find_tracked(uint64_t line) {
  for (int i = 0; i < TRACKED_PREFETCHES; ++i)
    if (tracked[i].valid && tracked[i].line == line)
      return i;
  return -1;
}

bool choose_prediction(uint64_t source_pc, uint64_t source_line,
                       uint64_t &target_line, int &pair_index) {
  unsigned int base = source_bucket(source_pc) * WAYS_PER_BUCKET;
  int best = -1;
  for (int w = 0; w < WAYS_PER_BUCKET; ++w) {
    int idx = static_cast<int>(base) + w;
    const PairEntry &e = pairs[idx];
    if (!e.valid || e.source_pc != source_pc || e.samples < 3 ||
        e.confidence < 3 || e.candidate_mask == 0)
      continue;
    if (best < 0 || e.confidence > pairs[best].confidence ||
        (e.confidence == pairs[best].confidence && e.samples > pairs[best].samples))
      best = idx;
  }
  if (best < 0)
    return false;

  const PairEntry &e = pairs[best];
  int selected_scale = 0;
  bool selected = false;
  // Prefer the simplest surviving relation when observations do not distinguish slopes.
  for (int magnitude = 0; magnitude <= 2 && !selected; ++magnitude) {
    for (int s = -2; s <= 2; ++s) {
      if ((s < 0 ? -s : s) != magnitude)
        continue;
      unsigned char bit = static_cast<unsigned char>(1u << (s + 2));
      if (e.candidate_mask & bit) {
        selected_scale = s;
        selected = true;
        break;
      }
    }
  }
  if (!selected)
    return false;

  int source_offset = static_cast<int>(source_line & 63ULL);
  int target_offset = e.intercept[selected_scale + 2] + selected_scale * source_offset;
  if (target_offset < 0 || target_offset >= 64)
    return false;

  uint64_t source_page = source_line >> 6;
  int64_t target_page;
  if (e.page_delta >= 0) {
    uint64_t d = static_cast<uint64_t>(e.page_delta);
    if (source_page > (UINT64_MAX >> 6) - d)
      return false;
    target_page = static_cast<int64_t>(source_page + d);
  } else {
    uint64_t d = static_cast<uint64_t>(-static_cast<int64_t>(e.page_delta));
    if (source_page < d)
      return false;
    target_page = static_cast<int64_t>(source_page - d);
  }
  if (target_page < 0 || static_cast<uint64_t>(target_page) > (UINT64_MAX >> 6))
    return false;
  target_line = (static_cast<uint64_t>(target_page) << 6) |
                static_cast<uint64_t>(target_offset);
  if (target_line == source_line)
    return false;
  pair_index = best;
  return true;
}
} // namespace

void pf_init() {
  memset(pairs, 0, sizeof(pairs));
  memset(history, 0, sizeof(history));
  memset(recent_requests, 0, sizeof(recent_requests));
  memset(tracked, 0, sizeof(tracked));
  event_number = 0;
  next_generation = 1;
  history_cursor = 0;
  request_cursor = 0;
  tracked_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++event_number;
  uint64_t line = addr >> 6;

  if (useful_prefetch) {
    int ti = find_tracked(line);
    if (ti >= 0) {
      reward_pair(tracked[ti].pair_index, tracked[ti].generation, 2);
      tracked[ti].valid = false;
    }
  }

  // Train the directional relation from the nearest preceding distinct load PC.
  for (int back = 1; back <= HISTORY_SIZE; ++back) {
    unsigned int pos = (history_cursor + HISTORY_SIZE - back) % HISTORY_SIZE;
    const HistoryEntry &h = history[pos];
    if (!h.valid)
      continue;
    if (h.pc == ip)
      continue;
    learn_relation(h.pc, h.line, ip, line);
    break;
  }

  uint64_t predicted_line = 0;
  int pair_index = -1;
  if (choose_prediction(ip, line, predicted_line, pair_index) &&
      !line_recently_requested(predicted_line)) {
    const PairEntry &e = pairs[pair_index];
    int fill_l1 = e.confidence >= 6 ? 1 : 0;
    if (prefetch_line(predicted_line << 6, fill_l1) != 0) {
      remember_request(predicted_line);
      if (fill_l1)
        remember_l1_prefetch(predicted_line, pair_index);
    }
  }

  HistoryEntry &h = history[history_cursor++ % HISTORY_SIZE];
  h.pc = ip;
  h.line = line;
  h.event = event_number;
  h.valid = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    int old = find_tracked(evicted_addr >> 6);
    if (old >= 0 && tracked[old].state == 2) {
      reward_pair(tracked[old].pair_index, tracked[old].generation, -2);
      tracked[old].valid = false;
    }
  }

  uint64_t line = addr >> 6;
  int ti = find_tracked(line);
  if (prefetch) {
    if (ti >= 0)
      tracked[ti].state = 2;
  } else if (ti >= 0 && tracked[ti].state == 1) {
    // A demand fill racing an accepted prefetch is evidence that it arrived too late.
    reward_pair(tracked[ti].pair_index, tracked[ti].generation, -1);
    tracked[ti].valid = false;
  }
}