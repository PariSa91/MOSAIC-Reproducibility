#include "pf_api.h"

namespace {
static const int STRIDE_ENTRIES = 1024;
static const int PAGE_ENTRIES = 128;
static const int CONTEXTS = 64;
static const int REQUEST_ENTRIES = 512;
static const uint64_t REQUEST_TTL = 4096;
static const int MIN_PAGE_LINES = 4;
static const int MIN_CONTEXT_PAGES = 3;
static const int MIN_JOINT_SUPPORT = 2;
#define FOOTPRINT_BAD_LIMIT 3
static const int FEEDBACK_ENTRIES = 512;

struct StrideEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  bool valid;
};

struct PageEntry {
  uint64_t page;
  uint64_t touched;
  uint64_t resident;
  uint64_t issued;
  uint64_t age;
  uint8_t role_context;
  uint8_t transition_context;
  bool valid;
};

struct RequestEntry {
  uint64_t line;
  uint64_t age;
  uint8_t context;
  uint8_t offset;
  bool valid;
  bool filled;
};

struct FeedbackEntry {
  uint16_t key;
  int8_t score;
  bool valid;
};

StrideEntry stride_table[STRIDE_ENTRIES];
PageEntry page_table[PAGE_ENTRIES];
RequestEntry requests[REQUEST_ENTRIES];
FeedbackEntry feedback[FEEDBACK_ENTRIES];
uint8_t role_pages[CONTEXTS];
uint8_t transition_pages[CONTEXTS];
uint8_t role_offsets[CONTEXTS][64];
uint8_t transition_offsets[CONTEXTS][64];
uint64_t clock_tick;
uint64_t page_age;
uint64_t request_age;
uint8_t previous_offset;
bool have_previous;

uint8_t role_context(uint64_t ip, int entry_offset) {
  uint64_t x = ip ^ (ip >> 17) ^ (ip >> 31);
  x ^= uint64_t(entry_offset + 1) * 0x9e3779b97f4a7c15ULL;
  x ^= x >> 23;
  return static_cast<uint8_t>(x & (CONTEXTS - 1));
}

uint8_t transition_context(uint64_t ip, int source_offset) {
  uint64_t x = ip ^ (ip >> 13) ^ (ip >> 29);
  x ^= uint64_t(source_offset + 3) * 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  return static_cast<uint8_t>(x & (CONTEXTS - 1));
}

int count_bits(uint64_t x) {
  int n = 0;
  while (x) {
    x &= x - 1;
    ++n;
  }
  return n;
}

uint8_t feedback_context(const PageEntry &p) {
  return static_cast<uint8_t>((unsigned(p.role_context) * 17u + unsigned(p.transition_context) * 29u) & 255u);
}

int feedback_slot(uint8_t context, int offset, uint16_t &key) {
  key = static_cast<uint16_t>(unsigned(context) * 64u + unsigned(offset));
  return static_cast<int>((unsigned(context) * 131u + unsigned(offset) * 17u) & (FEEDBACK_ENTRIES - 1));
}

int footprint_feedback(uint8_t context, int offset) {
  if (context == 255) return 0;
  uint16_t key;
  int slot = feedback_slot(context, offset, key);
  return feedback[slot].valid && feedback[slot].key == key ? feedback[slot].score : 0;
}

void train_footprint(uint8_t context, int offset, int delta) {
  if (context == 255) return;
  uint16_t key;
  int slot = feedback_slot(context, offset, key);
  FeedbackEntry &f = feedback[slot];
  if (!f.valid || f.key != key) {
    f.key = key;
    f.score = 0;
    f.valid = true;
  }
  int next = int(f.score) + delta;
  if (next > 7) next = 7;
  if (next < -7) next = -7;
  f.score = static_cast<int8_t>(next);
}

void increment_saturated(uint8_t &v) {
  if (v != 255) ++v;
}

void finalize_page(const PageEntry &p) {
  if (count_bits(p.touched) < MIN_PAGE_LINES) return;
  increment_saturated(role_pages[p.role_context]);
  increment_saturated(transition_pages[p.transition_context]);
  for (int off = 0; off < 64; ++off) {
    uint64_t bit = uint64_t(1) << off;
    if (p.touched & bit) {
      increment_saturated(role_offsets[p.role_context][off]);
      increment_saturated(transition_offsets[p.transition_context][off]);
    }
  }
}

int find_page(uint64_t page) {
  for (int i = 0; i < PAGE_ENTRIES; ++i)
    if (page_table[i].valid && page_table[i].page == page) return i;
  return -1;
}

int get_page(uint64_t page, uint64_t ip, int offset) {
  int found = find_page(page);
  if (found >= 0) {
    page_table[found].age = ++page_age;
    return found;
  }

  int victim = -1;
  for (int i = 0; i < PAGE_ENTRIES; ++i) {
    if (!page_table[i].valid) {
      victim = i;
      break;
    }
    if (victim < 0 || page_table[i].age < page_table[victim].age)
      victim = i;
  }
  if (page_table[victim].valid) finalize_page(page_table[victim]);

  PageEntry &p = page_table[victim];
  memset(&p, 0, sizeof(p));
  p.page = page;
  p.age = ++page_age;
  p.role_context = role_context(ip, offset);
  p.transition_context = transition_context(ip, have_previous ? previous_offset : 64);
  p.valid = true;
  return victim;
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    if (requests[i].valid && clock_tick - requests[i].age > REQUEST_TTL)
      requests[i].valid = false;
    if (requests[i].valid && requests[i].line == line) return i;
  }
  return -1;
}

void remember_request(uint64_t line, uint8_t context = 255) {
  int slot = -1;
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    if (!requests[i].valid) {
      slot = i;
      break;
    }
    if (slot < 0 || requests[i].age < requests[slot].age) slot = i;
  }
  requests[slot].line = line;
  requests[slot].age = ++request_age;
  requests[slot].context = context;
  requests[slot].offset = static_cast<uint8_t>(line & 63);
  requests[slot].filled = false;
  requests[slot].valid = true;
}

void issue_stride(uint64_t line, int64_t stride) {
  for (int d = 1; d <= 3; ++d) {
    int64_t delta = stride * d;
    uint64_t target;
    if (delta < 0) {
      uint64_t distance = static_cast<uint64_t>(-delta);
      if (distance > line) break;
      target = line - distance;
    } else {
      target = line + static_cast<uint64_t>(delta);
      if (target < line) break;
    }
    if ((target >> 6) != (line >> 6)) break;
    if (find_request(target) >= 0) continue;
    if (prefetch_line(target << 6, 1)) remember_request(target);
  }
}

void issue_joint_candidate(PageEntry &p) {
  int best_offset = -1;
  int best_score = -1;
  int best_role = 0;
  int best_transition = 0;

  if (role_pages[p.role_context] < MIN_CONTEXT_PAGES ||
      transition_pages[p.transition_context] < MIN_CONTEXT_PAGES)
    return;

  uint8_t context = feedback_context(p);
  for (int off = 0; off < 64; ++off) {
    uint64_t bit = uint64_t(1) << off;
    if ((p.touched & bit) || (p.issued & bit) || (p.resident & bit)) continue;

    int rs = role_offsets[p.role_context][off];
    int ts = transition_offsets[p.transition_context][off];
    if (rs < MIN_JOINT_SUPPORT || ts < MIN_JOINT_SUPPORT) continue;
    int feedback_score = footprint_feedback(context, off);
    if (feedback_score <= -FOOTPRINT_BAD_LIMIT) continue;

    uint64_t target_line = (p.page << 6) | static_cast<uint64_t>(off);
    if (find_request(target_line) >= 0) continue;

    int score = 32 * (rs < ts ? rs : ts) + rs + ts + 4 * feedback_score;
    if (score > best_score) {
      best_score = score;
      best_offset = off;
      best_role = rs;
      best_transition = ts;
    }
  }

  if (best_offset < 0) return;
  uint64_t target_line = (p.page << 6) | static_cast<uint64_t>(best_offset);
  int fill_l1 = (best_role >= 4 && best_transition >= 4) ? 1 : 0;
  if (prefetch_line(target_line << 6, fill_l1)) {
    remember_request(target_line, context);
    p.issued |= uint64_t(1) << best_offset;
  }
}
} // namespace

void pf_init() {
  memset(stride_table, 0, sizeof(stride_table));
  memset(page_table, 0, sizeof(page_table));
  memset(requests, 0, sizeof(requests));
  memset(feedback, 0, sizeof(feedback));
  memset(role_pages, 0, sizeof(role_pages));
  memset(transition_pages, 0, sizeof(transition_pages));
  memset(role_offsets, 0, sizeof(role_offsets));
  memset(transition_offsets, 0, sizeof(transition_offsets));
  clock_tick = 0;
  page_age = 0;
  request_age = 0;
  previous_offset = 0;
  have_previous = false;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)useful_prefetch;
  (void)type;
  ++clock_tick;

  uint64_t line = addr >> 6;
  int offset = static_cast<int>(line & 63);
  uint64_t page = line >> 6;
  int page_index = get_page(page, ip, offset);
  PageEntry &p = page_table[page_index];
  p.touched |= uint64_t(1) << offset;
  if (cache_hit) p.resident |= uint64_t(1) << offset;

  int req = find_request(line);
  if (req >= 0) {
    if (useful_prefetch) train_footprint(requests[req].context, requests[req].offset, 1);
    requests[req].valid = false;
  }

  StrideEntry &e = stride_table[ip % STRIDE_ENTRIES];
  if (!e.valid || e.tag != ip) {
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
  } else {
    int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
    if (stride != 0 && stride == e.stride) issue_stride(line, stride);
    if (stride != 0) e.stride = stride;
    e.last_line = line;
  }

  issue_joint_candidate(p);
  previous_offset = static_cast<uint8_t>(offset);
  have_previous = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    uint64_t old_line = evicted_addr >> 6;
    int old_page = find_page(old_line >> 6);
    if (old_page >= 0)
      page_table[old_page].resident &= ~(uint64_t(1) << (old_line & 63));
    int old_request = find_request(old_line);
    if (old_request >= 0) {
      if (requests[old_request].filled)
        train_footprint(requests[old_request].context, requests[old_request].offset, -1);
      requests[old_request].valid = false;
    }
  }

  uint64_t line = addr >> 6;
  if (prefetch) {
    int request = find_request(line);
    if (request >= 0) requests[request].filled = true;
  }
  int page_index = find_page(line >> 6);
  if (page_index >= 0)
    page_table[page_index].resident |= uint64_t(1) << (line & 63);
}