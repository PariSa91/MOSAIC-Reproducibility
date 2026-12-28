#include "pf_api.h"

namespace {
static const int STRIDE_ENTRIES = 1024;
static const int PAGE_ENTRIES = 128;
static const int EDGE_ENTRIES = 256;
static const int REQUEST_ENTRIES = 512;
static const uint64_t REQUEST_TTL = 2048;
static const int JOINT_MIN_SUPPORT = 2;

struct StrideEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  bool valid;
};

struct PageEntry {
  uint64_t page;
  uint64_t resident;
  uint64_t age;
  bool valid;
};

struct EdgeEntry {
  uint64_t source_page;
  uint64_t target_page;
  uint8_t source_offset;
  uint8_t target_offset;
  uint8_t support;
  uint64_t age;
  bool valid;
};

struct RequestEntry {
  uint64_t line;
  uint64_t age;
  bool valid;
};

StrideEntry stride_table[STRIDE_ENTRIES];
PageEntry page_table[PAGE_ENTRIES];
EdgeEntry edge_table[EDGE_ENTRIES];
RequestEntry request_table[REQUEST_ENTRIES];
uint64_t tick;
uint64_t page_clock;
uint64_t edge_clock;
uint64_t previous_page;
uint8_t previous_offset;
bool have_previous;

int find_page(uint64_t page) {
  for (int i = 0; i < PAGE_ENTRIES; ++i)
    if (page_table[i].valid && page_table[i].page == page) return i;
  return -1;
}

int get_page(uint64_t page) {
  int found = find_page(page);
  if (found >= 0) {
    page_table[found].age = ++page_clock;
    return found;
  }
  int victim = -1;
  for (int i = 0; i < PAGE_ENTRIES; ++i) {
    if (!page_table[i].valid) { victim = i; break; }
    if (victim < 0 || page_table[i].age < page_table[victim].age) victim = i;
  }
  PageEntry &p = page_table[victim];
  p.page = page;
  p.resident = 0;
  p.age = ++page_clock;
  p.valid = true;
  return victim;
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    RequestEntry &r = request_table[i];
    if (r.valid && tick - r.age > REQUEST_TTL) r.valid = false;
    if (r.valid && r.line == line) return i;
  }
  return -1;
}

void forget_request(uint64_t line) {
  int i = find_request(line);
  if (i >= 0) request_table[i].valid = false;
}

void remember_request(uint64_t line) {
  int slot = -1;
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    if (!request_table[i].valid) { slot = i; break; }
    if (slot < 0 || request_table[i].age < request_table[slot].age) slot = i;
  }
  request_table[slot].line = line;
  request_table[slot].age = tick;
  request_table[slot].valid = true;
}

bool line_is_resident(uint64_t line) {
  int p = find_page(line >> 6);
  return p >= 0 && (page_table[p].resident & (uint64_t(1) << (line & 63)));
}

bool request_line(uint64_t line, int fill_l1) {
  if (line_is_resident(line) || find_request(line) >= 0) return false;
  if (prefetch_line(line << 6, fill_l1)) {
    remember_request(line);
    return true;
  }
  return false;
}

void issue_ip_stride(uint64_t line, int64_t stride, int cache_hit) {
  static const int STRIDE_LEAD = 3;
  const int d = STRIDE_LEAD + (cache_hit ? 0 : 1);
  uint64_t target;
  if (stride < 0) {
    uint64_t distance = static_cast<uint64_t>(-stride) * static_cast<uint64_t>(d);
    if (distance > line) return;
    target = line - distance;
  } else {
    uint64_t distance = static_cast<uint64_t>(stride) * static_cast<uint64_t>(d);
    target = line + distance;
    if (target < line) return;
  }
  if ((target >> 6) != (line >> 6)) return;
  request_line(target, 1);
}

int find_edge(uint64_t source_page, int source_offset,
              uint64_t target_page, int target_offset) {
  for (int i = 0; i < EDGE_ENTRIES; ++i) {
    const EdgeEntry &e = edge_table[i];
    if (e.valid && e.source_page == source_page &&
        e.source_offset == source_offset && e.target_page == target_page &&
        e.target_offset == target_offset) return i;
  }
  return -1;
}

void train_edge(uint64_t source_page, int source_offset,
                uint64_t target_page, int target_offset) {
  int found = find_edge(source_page, source_offset, target_page, target_offset);
  if (found >= 0) {
    EdgeEntry &e = edge_table[found];
    if (e.support < 15) ++e.support;
    e.age = ++edge_clock;
    return;
  }
  int victim = -1;
  for (int i = 0; i < EDGE_ENTRIES; ++i) {
    if (!edge_table[i].valid) { victim = i; break; }
    if (victim < 0 || edge_table[i].age < edge_table[victim].age) victim = i;
  }
  EdgeEntry &e = edge_table[victim];
  e.source_page = source_page;
  e.target_page = target_page;
  e.source_offset = static_cast<uint8_t>(source_offset);
  e.target_offset = static_cast<uint8_t>(target_offset);
  e.support = 1;
  e.age = ++edge_clock;
  e.valid = true;
}

void issue_joint_prediction(uint64_t line, uint64_t page, int offset,
                            int64_t predicted_stride, uint8_t stride_confidence) {
  if (predicted_stride <= 0 || stride_confidence < 2) return;
  uint64_t candidate = line + static_cast<uint64_t>(predicted_stride);
  if (candidate <= line) return;

  for (int i = 0; i < EDGE_ENTRIES; ++i) {
    EdgeEntry &e = edge_table[i];
    if (!e.valid || e.source_page != page || e.source_offset != offset ||
        e.support < JOINT_MIN_SUPPORT) continue;
    uint64_t edge_line = (e.target_page << 6) | e.target_offset;
    if (edge_line != candidate) continue;

    int target_page_index = find_page(e.target_page);
    if (target_page_index < 0 || page_table[target_page_index].resident == 0) continue;
    int fill_l1 = (e.support >= 3 && stride_confidence >= 3) ? 1 : 0;
    if (request_line(candidate, fill_l1)) e.age = ++edge_clock;
    return;
  }
}
} // namespace

void pf_init() {
  memset(stride_table, 0, sizeof(stride_table));
  memset(page_table, 0, sizeof(page_table));
  memset(edge_table, 0, sizeof(edge_table));
  memset(request_table, 0, sizeof(request_table));
  tick = 0;
  page_clock = 0;
  edge_clock = 0;
  previous_page = 0;
  previous_offset = 0;
  have_previous = false;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)useful_prefetch;
  (void)type;
  ++tick;
  uint64_t line = addr >> 6;
  uint64_t page = line >> 6;
  int offset = static_cast<int>(line & 63);

  int current_page_index = find_page(page);
  if (current_page_index >= 0 && cache_hit)
    page_table[current_page_index].resident |= uint64_t(1) << offset;
  forget_request(line);

  // Learn only page transitions for which both pages had L1 residency evidence.
  if (have_previous && previous_page != page) {
    int source_index = find_page(previous_page);
    int target_index = find_page(page);
    if (source_index >= 0 && target_index >= 0 &&
        page_table[source_index].resident != 0 &&
        page_table[target_index].resident != 0) {
      train_edge(previous_page, previous_offset, page, offset);
    }
  }

  StrideEntry &s = stride_table[ip % STRIDE_ENTRIES];
  int64_t observed_stride = 0;
  uint8_t confidence = 0;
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
      if (s.confidence >= 2) issue_ip_stride(line, s.stride, cache_hit);
    }
  }
  confidence = s.confidence;
  issue_joint_prediction(line, page, offset, s.stride, confidence);

  int page_index = get_page(page);
  if (cache_hit) page_table[page_index].resident |= uint64_t(1) << offset;
  previous_page = page;
  previous_offset = static_cast<uint8_t>(offset);
  have_previous = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) {
    uint64_t old_line = evicted_addr >> 6;
    int old_page = find_page(old_line >> 6);
    if (old_page >= 0)
      page_table[old_page].resident &= ~(uint64_t(1) << (old_line & 63));
    forget_request(old_line);
  }
  uint64_t line = addr >> 6;
  int page_index = get_page(line >> 6);
  page_table[page_index].resident |= uint64_t(1) << (line & 63);
  forget_request(line);
}