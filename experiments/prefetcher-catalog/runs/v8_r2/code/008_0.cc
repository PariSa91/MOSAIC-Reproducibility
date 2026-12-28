#include "pf_api.h"

namespace {
#define BASE_LEAD_EVENTS 8

constexpr int PAGE_BUCKETS = 64;
constexpr int PAGE_WAYS = 2;
constexpr int NODES_PER_PAGE = 16;
constexpr int REQUEST_BUCKETS = 256;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr uint32_t REQUEST_LIFETIME = 128;
constexpr int MAX_CHAIN_STEPS = 8;

struct OffsetNode {
  uint8_t offset;
  uint8_t successor;
  uint8_t confidence;
  uint8_t gap;
  uint8_t age;
  uint8_t valid;
};

struct PageEntry {
  uint64_t tag;
  uint32_t previous_event;
  uint8_t previous_offset;
  uint8_t have_previous;
  uint8_t valid;
  OffsetNode nodes[NODES_PER_PAGE];
};

struct RequestEntry {
  uint64_t line;
  uint32_t issue_event;
  uint8_t valid;
  uint8_t l1_request;
  uint16_t reserved;
};

PageEntry pages[PAGE_BUCKETS * PAGE_WAYS];
RequestEntry requests[REQUEST_BUCKETS];
uint64_t resident_lines[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint32_t load_event;
uint8_t arrival_lead;

uint32_t mix32(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int page_bucket(uint64_t tag) {
  return static_cast<int>(mix32(tag) & (PAGE_BUCKETS - 1));
}

int request_bucket(uint64_t line) {
  return static_cast<int>((line * 11400714819323198485ULL >> 56) & (REQUEST_BUCKETS - 1));
}

bool request_expired(const RequestEntry& r) {
  return static_cast<uint32_t>(load_event - r.issue_event) > REQUEST_LIFETIME;
}

int find_request(uint64_t line) {
  const int i = request_bucket(line);
  RequestEntry& r = requests[i];
  if (r.valid && request_expired(r)) r.valid = 0;
  return (r.valid && r.line == line) ? i : -1;
}

void remember_request(uint64_t line, bool l1_request) {
  RequestEntry& r = requests[request_bucket(line)];
  r.line = line;
  r.issue_event = load_event;
  r.l1_request = l1_request ? 1 : 0;
  r.valid = 1;
}

bool line_is_resident(uint64_t line) {
  const int base = static_cast<int>(line & (SETS - 1)) * WAYS;
  for (int w = 0; w < WAYS; ++w) {
    const int i = base + w;
    if (resident_valid[i] && resident_lines[i] == line) return true;
  }
  return false;
}

PageEntry& get_page(uint64_t tag) {
  const int base = page_bucket(tag) * PAGE_WAYS;
  int victim = base;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageEntry& p = pages[base + w];
    if (p.valid && p.tag == tag) return p;
    if (!p.valid || (pages[victim].valid &&
        static_cast<uint32_t>(load_event - p.previous_event) >
        static_cast<uint32_t>(load_event - pages[victim].previous_event)))
      victim = base + w;
  }
  PageEntry& p = pages[victim];
  memset(&p, 0, sizeof(p));
  p.valid = 1;
  p.tag = tag;
  return p;
}

int find_node(PageEntry& p, uint8_t offset) {
  for (int i = 0; i < NODES_PER_PAGE; ++i)
    if (p.nodes[i].valid && p.nodes[i].offset == offset) return i;
  return -1;
}

int get_node(PageEntry& p, uint8_t offset) {
  int found = find_node(p, offset);
  if (found >= 0) return found;

  int victim = -1;
  for (int i = 0; i < NODES_PER_PAGE; ++i) {
    if (!p.nodes[i].valid) {
      victim = i;
      break;
    }
    if (victim < 0 || p.nodes[i].age > p.nodes[victim].age) victim = i;
  }

  OffsetNode& n = p.nodes[victim];
  memset(&n, 0, sizeof(n));
  n.offset = offset;
  n.valid = 1;
  return victim;
}

void touch_nodes(PageEntry& p, int current) {
  for (int i = 0; i < NODES_PER_PAGE; ++i) {
    OffsetNode& n = p.nodes[i];
    if (!n.valid || i == current) continue;
    if (n.age < 255) ++n.age;
  }
  p.nodes[current].age = 0;
}

void train_transition(OffsetNode& source, uint8_t target, uint32_t elapsed) {
  if (source.successor == target && source.confidence != 0) {
    if (source.confidence < 7) ++source.confidence;
    const uint8_t sample = static_cast<uint8_t>(elapsed > 255 ? 255 : (elapsed ? elapsed : 1));
    source.gap = static_cast<uint8_t>((3U * source.gap + sample + 2U) / 4U);
    if (source.gap == 0) source.gap = 1;
    return;
  }

  if (source.confidence <= 1) {
    source.successor = target;
    source.confidence = 1;
    source.gap = static_cast<uint8_t>(elapsed > 255 ? 255 : (elapsed ? elapsed : 1));
  } else {
    --source.confidence;
  }
}

void update_arrival_lead(uint32_t sample) {
  if (sample == 0) sample = 1;
  if (sample > 64) sample = 64;
  int next = (3 * static_cast<int>(arrival_lead) + static_cast<int>(sample) + 2) / 4;
  if (next < 1) next = 1;
  if (next > 64) next = 64;
  arrival_lead = static_cast<uint8_t>(next);
}
}

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(requests, 0, sizeof(requests));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  load_event = 0;
  arrival_lead = BASE_LEAD_EVENTS;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  ++load_event;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63U);

  const int demand_request = find_request(line);
  if (demand_request >= 0) requests[demand_request].valid = 0;

  PageEntry& page = get_page(page_tag);
  const int current_node = get_node(page, offset);
  touch_nodes(page, current_node);

  if (page.have_previous && page.previous_offset != offset) {
    const int source_index = find_node(page, page.previous_offset);
    if (source_index >= 0) {
      const uint32_t elapsed = static_cast<uint32_t>(load_event - page.previous_event);
      train_transition(page.nodes[source_index], offset, elapsed);
    }
  }

  // Follow the strongest recurring path until its predicted use lead reaches
  // the measured arrival lead, or until no supported successor remains.
  uint8_t target_offset = offset;
  uint8_t path_confidence = 7;
  uint32_t predicted_lead = 0;
  uint64_t visited = (1ULL << offset);
  int cursor = current_node;
  bool have_target = false;

  for (int step = 0; step < MAX_CHAIN_STEPS; ++step) {
    const OffsetNode& source = page.nodes[cursor];
    if (!source.valid || source.confidence < 2) break;
    const uint8_t next_offset = source.successor;
    if (visited & (1ULL << next_offset)) break;
    visited |= (1ULL << next_offset);

    predicted_lead += source.gap ? source.gap : 1;
    if (source.confidence < path_confidence) path_confidence = source.confidence;
    target_offset = next_offset;
    have_target = true;

    if (predicted_lead >= arrival_lead) break;
    cursor = find_node(page, next_offset);
    if (cursor < 0) break;
  }

  if (have_target) {
    const uint64_t target_line = (page_tag << 6) | target_offset;
    if (target_line != line && !line_is_resident(target_line) && find_request(target_line) < 0) {
      // Strong transitions predicted near the observed arrival lead may enter L1;
      // uncertain or poorly timed targets are kept at L2.
      const uint32_t lead_low = arrival_lead / 2U;
      const uint32_t lead_high = static_cast<uint32_t>(arrival_lead) * 2U;
      const bool well_timed = predicted_lead >= lead_low && predicted_lead <= lead_high;
      const bool fill_l1 = path_confidence >= 4 && well_timed;
      if (prefetch_line(target_line << 6, fill_l1 ? 1 : 0) != 0)
        remember_request(target_line, fill_l1);
    }
  }

  page.previous_offset = offset;
  page.previous_event = load_event;
  page.have_previous = 1;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)evicted_addr;
  const uint64_t line = addr >> 6;

  if (set >= 0 && set < SETS && way >= 0 && way < WAYS) {
    const int i = set * WAYS + way;
    resident_lines[i] = line;
    resident_valid[i] = 1;
  }

  const int request = find_request(line);
  if (request >= 0) {
    RequestEntry& r = requests[request];
    if (prefetch && r.l1_request) {
      const uint32_t sample = static_cast<uint32_t>(load_event - r.issue_event);
      update_arrival_lead(sample);
    }
    r.valid = 0;
  }
}