#include "pf_api.h"

namespace {
// Behavioral parameters; neither is an array size or geometry constant.
static const int FOOTPRINT_PAGE_BUDGET = 2;
static const int FOOTPRINT_MIN_SUPPORT = 3;

static const int STRIDE_ENTRIES = 1024;
static const int PAGE_ENTRIES = 256;
static const int CONTEXT_ENTRIES = 256;
static const int REQUEST_ENTRIES = 1024;
static const uint64_t REQUEST_TTL = 1024;

struct StrideEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  bool valid;
};

// A footprint context is keyed by the load PC and the first line offset
// observed for a physical page. Counts summarize completed pages in that cohort.
struct ContextEntry {
  uint64_t ip;
  uint64_t age;
  uint8_t trigger_offset;
  uint8_t pages;
  uint8_t decay_count;
  uint8_t offset_count[64];
  bool valid;
};

struct PageEntry {
  uint64_t page;
  uint64_t touched;
  uint64_t resident;
  uint64_t issued;
  uint64_t age;
  uint64_t trigger_ip;
  uint8_t trigger_offset;
  uint8_t issued_count;
  bool valid;
};

struct RequestEntry {
  uint64_t line;
  uint64_t age;
  bool valid;
};

StrideEntry stride_table[STRIDE_ENTRIES];
ContextEntry contexts[CONTEXT_ENTRIES];
PageEntry pages[PAGE_ENTRIES];
RequestEntry requests[REQUEST_ENTRIES];
uint64_t tick;
uint64_t context_clock;
uint64_t page_clock;

int find_context(uint64_t ip, int offset) {
  for (int i = 0; i < CONTEXT_ENTRIES; ++i) {
    const ContextEntry &c = contexts[i];
    if (c.valid && c.ip == ip && c.trigger_offset == offset) return i;
  }
  return -1;
}

int get_context(uint64_t ip, int offset) {
  int found = find_context(ip, offset);
  if (found >= 0) {
    contexts[found].age = ++context_clock;
    return found;
  }
  int victim = -1;
  for (int i = 0; i < CONTEXT_ENTRIES; ++i) {
    if (!contexts[i].valid) { victim = i; break; }
    if (victim < 0 || contexts[i].age < contexts[victim].age) victim = i;
  }
  ContextEntry &c = contexts[victim];
  memset(&c, 0, sizeof(c));
  c.ip = ip;
  c.trigger_offset = static_cast<uint8_t>(offset);
  c.age = ++context_clock;
  c.valid = true;
  return victim;
}

int find_page(uint64_t page) {
  for (int i = 0; i < PAGE_ENTRIES; ++i)
    if (pages[i].valid && pages[i].page == page) return i;
  return -1;
}

void finalize_page(const PageEntry &p) {
  int ci = find_context(p.trigger_ip, p.trigger_offset);
  if (ci < 0) return;
  ContextEntry &c = contexts[ci];
  c.age = ++context_clock;
  if (++c.decay_count >= 32) {
    c.decay_count = 0;
    if (c.pages) --c.pages;
    for (int off = 0; off < 64; ++off)
      if (c.offset_count[off]) --c.offset_count[off];
  }
  if (c.pages < 15) ++c.pages;
  for (int off = 0; off < 64; ++off) {
    if ((p.touched & (uint64_t(1) << off)) && c.offset_count[off] < 15)
      ++c.offset_count[off];
  }
}

int get_page(uint64_t page, uint64_t trigger_ip, int trigger_offset) {
  int found = find_page(page);
  if (found >= 0) {
    pages[found].age = ++page_clock;
    return found;
  }
  int victim = -1;
  for (int i = 0; i < PAGE_ENTRIES; ++i) {
    if (!pages[i].valid) { victim = i; break; }
    if (victim < 0 || pages[i].age < pages[victim].age) victim = i;
  }
  if (pages[victim].valid) finalize_page(pages[victim]);
  PageEntry &p = pages[victim];
  memset(&p, 0, sizeof(p));
  p.page = page;
  p.trigger_ip = trigger_ip;
  p.trigger_offset = static_cast<uint8_t>(trigger_offset);
  p.touched = uint64_t(1) << trigger_offset;
  p.age = ++page_clock;
  p.valid = true;
  get_context(trigger_ip, trigger_offset);
  return victim;
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    RequestEntry &r = requests[i];
    if (r.valid && tick - r.age > REQUEST_TTL) r.valid = false;
    if (r.valid && r.line == line) return i;
  }
  return -1;
}

void forget_request(uint64_t line) {
  int ri = find_request(line);
  if (ri >= 0) requests[ri].valid = false;
}

void remember_request(uint64_t line) {
  int slot = -1;
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    if (!requests[i].valid) { slot = i; break; }
    if (slot < 0 || requests[i].age < requests[slot].age) slot = i;
  }
  requests[slot].line = line;
  requests[slot].age = tick;
  requests[slot].valid = true;
}

bool line_is_resident(uint64_t line) {
  int pi = find_page(line >> 6);
  return pi >= 0 && (pages[pi].resident & (uint64_t(1) << (line & 63)));
}

bool request_line(uint64_t line, int fill_l1) {
  if (line_is_resident(line) || find_request(line) >= 0) return false;
  if (prefetch_line(line << 6, fill_l1)) {
    remember_request(line);
    return true;
  }
  return false;
}

void issue_ip_stride(uint64_t line, int64_t stride) {
  for (int d = 1; d <= 3; ++d) {
    uint64_t target;
    if (stride < 0) {
      uint64_t distance = static_cast<uint64_t>(-stride) * static_cast<uint64_t>(d);
      if (distance > line) break;
      target = line - distance;
    } else {
      uint64_t distance = static_cast<uint64_t>(stride) * static_cast<uint64_t>(d);
      target = line + distance;
      if (target < line) break;
    }
    if ((target >> 6) != (line >> 6)) break;
    request_line(target, 1);
  }
}

bool is_stride_candidate(uint64_t line, uint64_t target, int64_t stride,
                         uint8_t confidence) {
  if (confidence < 2 || stride <= 0) return false;
  for (int d = 1; d <= 3; ++d) {
    uint64_t distance = static_cast<uint64_t>(stride) * static_cast<uint64_t>(d);
    uint64_t candidate = line + distance;
    if (candidate < line || (candidate >> 6) != (line >> 6)) break;
    if (candidate == target) return true;
  }
  return false;
}

void issue_footprint_candidate(PageEntry &p, uint64_t current_line,
                               int64_t stride, uint8_t confidence) {
  if (p.issued_count >= FOOTPRINT_PAGE_BUDGET) return;
  int ci = find_context(p.trigger_ip, p.trigger_offset);
  if (ci < 0) return;
  ContextEntry &c = contexts[ci];
  c.age = ++context_clock;
  if (c.pages < 2) return;

  int best = -1;
  int best_score = -1;
  for (int off = 0; off < 64; ++off) {
    uint64_t bit = uint64_t(1) << off;
    if ((p.touched & bit) || (p.issued & bit)) continue;
    int support = c.offset_count[off];
    if (support < FOOTPRINT_MIN_SUPPORT) continue;
    uint64_t target = (p.page << 6) | static_cast<uint64_t>(off);
    bool aligned = is_stride_candidate(current_line, target, stride, confidence);
    // Stride agreement breaks ties and permits L1 placement; footprint support
    // remains the admission evidence for the spatial candidate itself.
    int score = support * 4 + (aligned ? 3 : 0);
    if (score > best_score) {
      best_score = score;
      best = off;
    }
  }
  if (best < 0) return;

  uint64_t target = (p.page << 6) | static_cast<uint64_t>(best);
  uint64_t bit = uint64_t(1) << best;
  if (target == current_line || line_is_resident(target) || find_request(target) >= 0) {
    p.issued |= bit;
    ++p.issued_count;
    return;
  }
  bool aligned = is_stride_candidate(current_line, target, stride, confidence);
  // Unaligned footprint candidates are kept out of L1 to reduce pollution.
  int fill_l1 = aligned ? 1 : 0;
  if (request_line(target, fill_l1)) {
    p.issued |= bit;
    ++p.issued_count;
  }
}
} // namespace

void pf_init() {
  memset(stride_table, 0, sizeof(stride_table));
  memset(contexts, 0, sizeof(contexts));
  memset(pages, 0, sizeof(pages));
  memset(requests, 0, sizeof(requests));
  tick = 0;
  context_clock = 0;
  page_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)useful_prefetch;
  (void)type;
  ++tick;
  uint64_t line = addr >> 6;
  uint64_t page = line >> 6;
  int offset = static_cast<int>(line & 63);
  int pi = find_page(page);
  if (pi >= 0 && cache_hit)
    pages[pi].resident |= uint64_t(1) << offset;
  forget_request(line);

  StrideEntry &s = stride_table[ip % STRIDE_ENTRIES];
  int64_t observed_stride = 0;
  if (!s.valid || s.tag != ip) {
    s.tag = ip;
    s.last_line = line;
    s.stride = 0;
    s.confidence = 0;
    s.valid = true;
  } else {
    observed_stride = static_cast<int64_t>(line) - static_cast<int64_t>(s.last_line);
    if (observed_stride != 0) {
      if (observed_stride == s.stride) {
        if (s.confidence < 15) ++s.confidence;
      } else {
        s.stride = observed_stride;
        s.confidence = 1;
      }
      s.last_line = line;
      if (s.confidence >= 2) issue_ip_stride(line, s.stride);
    }
  }

  pi = get_page(page, ip, offset);
  PageEntry &p = pages[pi];
  p.age = ++page_clock;
  p.touched |= uint64_t(1) << offset;
  if (cache_hit) p.resident |= uint64_t(1) << offset;

  // The footprint cohort selects what is likely to be used; the active stride
  // predictor supplies a timely direction/placement signal on the same load.
  issue_footprint_candidate(p, line, s.stride, s.confidence);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) {
    uint64_t old_line = evicted_addr >> 6;
    int old_page = find_page(old_line >> 6);
    if (old_page >= 0)
      pages[old_page].resident &= ~(uint64_t(1) << (old_line & 63));
    forget_request(old_line);
  }
  uint64_t line = addr >> 6;
  int page_index = find_page(line >> 6);
  if (page_index >= 0)
    pages[page_index].resident |= uint64_t(1) << (line & 63);
  forget_request(line);
}