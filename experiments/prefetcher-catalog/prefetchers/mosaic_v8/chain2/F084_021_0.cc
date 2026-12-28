#include "pf_api.h"

namespace {
#define MAX_SAME_SET_LEAD 6
#define OBSERVATION_WINDOW_LOADS 96

constexpr int PC_ENTRIES = 256;
constexpr int PAGE_BUCKETS = 48;
constexpr int PAGE_WAYS = 2;
constexpr int PAGE_ENTRIES = PAGE_BUCKETS * PAGE_WAYS;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int REQUEST_BUCKETS = 128;
constexpr int REQUEST_WAYS = 2;
constexpr uint32_t REQUEST_LIFETIME = 512;
#define REFUSAL_RETRY_LOADS 8
constexpr int STRIDE_DEGREE = 12;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t valid;
};

struct PageEntry {
  uint64_t tag;
  uint64_t cohort_mask;
  uint64_t active_mask;
  uint64_t blocked_mask;
  uint32_t last_touch;
  uint32_t anchor_clock;
  uint16_t base_fill[SETS];
  uint8_t evidence[64];
  uint8_t lead[64];
  uint8_t active_lead[64];
  uint8_t valid;
  uint8_t active;
};

struct RequestEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t valid;
  uint8_t accepted;
};

PcEntry pc_table[PC_ENTRIES];
PageEntry page_table[PAGE_ENTRIES];
RequestEntry requests[REQUEST_BUCKETS * REQUEST_WAYS];
uint64_t resident_lines[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint8_t resident_prefetched[SETS * WAYS];
uint8_t resident_used[SETS * WAYS];
uint16_t set_fill_count[SETS];
uint32_t load_clock;

uint32_t mix32(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int page_bucket(uint64_t page_tag) {
  return static_cast<int>(mix32(page_tag) % PAGE_BUCKETS);
}

PageEntry* find_page(uint64_t page_tag) {
  const int base = page_bucket(page_tag) * PAGE_WAYS;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageEntry& p = page_table[base + w];
    if (p.valid && p.tag == page_tag) return &p;
  }
  return nullptr;
}

PageEntry& get_page(uint64_t page_tag) {
  const int base = page_bucket(page_tag) * PAGE_WAYS;
  int victim = base;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageEntry& p = page_table[base + w];
    if (p.valid && p.tag == page_tag) {
      p.last_touch = load_clock;
      return p;
    }
    if (!p.valid) {
      victim = base + w;
      break;
    }
    if (static_cast<uint32_t>(load_clock - p.last_touch) >
        static_cast<uint32_t>(load_clock - page_table[victim].last_touch))
      victim = base + w;
  }
  PageEntry& p = page_table[victim];
  memset(&p, 0, sizeof(p));
  p.valid = 1;
  p.tag = page_tag;
  p.last_touch = load_clock;
  return p;
}

int request_bucket(uint64_t line) {
  return static_cast<int>((line * 11400714819323198485ULL >> 57) &
                          (REQUEST_BUCKETS - 1));
}

int find_request(uint64_t line) {
  const int base = request_bucket(line) * REQUEST_WAYS;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    RequestEntry& r = requests[base + w];
    const uint32_t lifetime = r.accepted ? REQUEST_LIFETIME : REFUSAL_RETRY_LOADS;
    if (r.valid && static_cast<uint32_t>(load_clock - r.stamp) > lifetime)
      r.valid = 0;
    if (r.valid && r.line == line) return base + w;
  }
  return -1;
}

void remember_request(uint64_t line, bool accepted) {
  const int base = request_bucket(line) * REQUEST_WAYS;
  int victim = base;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    const int i = base + w;
    RequestEntry& r = requests[i];
    const uint32_t lifetime = r.accepted ? REQUEST_LIFETIME : REFUSAL_RETRY_LOADS;
    if (r.valid && static_cast<uint32_t>(load_clock - r.stamp) > lifetime)
      r.valid = 0;
    if (r.valid && r.line == line) {
      victim = i;
      break;
    }
    if (!r.valid) {
      victim = i;
      break;
    }
    if (static_cast<uint32_t>(load_clock - r.stamp) >
        static_cast<uint32_t>(load_clock - requests[victim].stamp))
      victim = i;
  }
  requests[victim].line = line;
  requests[victim].stamp = load_clock;
  requests[victim].valid = 1;
  requests[victim].accepted = accepted ? 1 : 0;
}

bool line_is_resident(uint64_t line) {
  const int base = static_cast<int>(line & (SETS - 1)) * WAYS;
  for (int w = 0; w < WAYS; ++w) {
    const int i = base + w;
    if (resident_valid[i] && resident_lines[i] == line) return true;
  }
  return false;
}

bool issue_prefetch(uint64_t line, int fill_l1) {
  if (line_is_resident(line) || find_request(line) >= 0) return false;
  const bool accepted = prefetch_line(line << 6, fill_l1) != 0;
  remember_request(line, accepted);
  return accepted;
}

void commit_observation(PageEntry& p) {
  if (!p.active) return;
  uint64_t bits = p.active_mask;
  while (bits) {
    const int off = __builtin_ctzll(bits);
    bits &= bits - 1;
    const uint64_t bit = 1ULL << off;
    if (p.blocked_mask & bit) continue;
    const uint8_t observed_lead = p.active_lead[off];
    const uint8_t old_count = p.evidence[off];
    if (old_count == 0) {
      p.lead[off] = observed_lead;
    } else {
      const unsigned denom = (old_count < 7) ? (old_count + 1U) : 8U;
      const unsigned numer = static_cast<unsigned>(p.lead[off]) *
                             ((old_count < 7) ? old_count : 7U) + observed_lead;
      p.lead[off] = static_cast<uint8_t>(numer / denom);
    }
    if (p.evidence[off] < 7) ++p.evidence[off];
    p.cohort_mask |= bit;
  }
  p.active_mask = 0;
  p.active = 0;
}

void start_observation(PageEntry& p) {
  p.active = 1;
  p.active_mask = 0;
  p.anchor_clock = load_clock;
  for (int s = 0; s < SETS; ++s) p.base_fill[s] = set_fill_count[s];
}

void observe_demand(PageEntry& p, uint8_t offset) {
  const uint64_t bit = 1ULL << offset;
  p.blocked_mask &= ~bit;
  if (!p.active) return;
  if (p.active_mask & bit) return;
  p.active_mask |= bit;
  const int set = offset;
  const uint16_t delta = static_cast<uint16_t>(set_fill_count[set] - p.base_fill[set]);
  p.active_lead[offset] = static_cast<uint8_t>(
      delta > MAX_SAME_SET_LEAD ? (MAX_SAME_SET_LEAD + 1) : delta);
}

void remove_evicted_unused(uint64_t line) {
  PageEntry* p = find_page(line >> 6);
  if (!p) return;
  const int off = static_cast<int>(line & 63U);
  const uint64_t bit = 1ULL << off;
  p->evidence[off] = 0;
  p->lead[off] = static_cast<uint8_t>(MAX_SAME_SET_LEAD + 1);
  p->cohort_mask &= ~bit;
  p->active_mask &= ~bit;
  p->blocked_mask |= bit;
}

void issue_cohort(PageEntry& p, uint64_t page_tag, uint8_t current_offset) {
  uint64_t selected = 0;
  for (int issued = 0; issued < 2; ++issued) {
    int best_off = -1;
    int best_score = -1;
    uint64_t bits = p.cohort_mask;
    while (bits) {
      const int off = __builtin_ctzll(bits);
      bits &= bits - 1;
      const uint64_t bit = 1ULL << off;
      const uint8_t ev = p.evidence[off];
      const uint8_t lead = p.lead[off];
      if (off == current_offset || (selected & bit) || (p.blocked_mask & bit)) continue;
      if (ev < 2 || lead > MAX_SAME_SET_LEAD) continue;
      if (p.active && (p.active_mask & bit)) continue;
      const uint64_t target = (page_tag << 6) | static_cast<uint64_t>(off);
      if (line_is_resident(target) || find_request(target) >= 0) continue;
      const int score = static_cast<int>(ev) * 16 - static_cast<int>(lead) * 2;
      if (score > best_score) {
        best_score = score;
        best_off = off;
      }
    }
    if (best_off < 0) break;
    const uint64_t bit = 1ULL << best_off;
    selected |= bit;
    const uint64_t target = (page_tag << 6) | static_cast<uint64_t>(best_off);
    const bool promote_l1 = p.evidence[best_off] >= 4 && p.lead[best_off] <= 2;
    if (!issue_prefetch(target, promote_l1 ? 1 : 0)) break;
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(page_table, 0, sizeof(page_table));
  memset(requests, 0, sizeof(requests));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(resident_prefetched, 0, sizeof(resident_prefetched));
  memset(resident_used, 0, sizeof(resident_used));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63U);

  const int pending = find_request(line);
  if (pending >= 0) requests[pending].valid = 0;
  if (useful_prefetch) {
    const int base = static_cast<int>(line & (SETS - 1)) * WAYS;
    for (int w = 0; w < WAYS; ++w) {
      const int i = base + w;
      if (resident_valid[i] && resident_lines[i] == line && resident_prefetched[i])
        resident_used[i] = 1;
    }
  }

  PageEntry& page = get_page(page_tag);
  if (page.active &&
      static_cast<uint32_t>(load_clock - page.anchor_clock) > OBSERVATION_WINDOW_LOADS)
    commit_observation(page);
  if (useful_prefetch) {
    if (page.active) commit_observation(page);
    start_observation(page);
  }
  observe_demand(page, offset);

  // Let the page-cohort candidates use available request slots before stride support.
  issue_cohort(page, page_tag, offset);

  PcEntry& pc = pc_table[mix32(ip) & (PC_ENTRIES - 1)];
  if (!pc.valid || pc.tag != ip) {
    memset(&pc, 0, sizeof(pc));
    pc.valid = 1;
    pc.tag = ip;
    pc.last_line = line;
  } else {
    const int64_t stride = static_cast<int64_t>(line) -
                           static_cast<int64_t>(pc.last_line);
    if (stride != 0) {
      if (stride == pc.stride) {
        for (int d = 1; d <= STRIDE_DEGREE; ++d) {
          const int64_t signed_target = static_cast<int64_t>(line) + stride * d;
          if (signed_target < 0) break;
          const uint64_t target = static_cast<uint64_t>(signed_target);
          if ((target >> 6) != (line >> 6)) break;
          issue_prefetch(target, 1);
        }
      }
      pc.stride = stride;
    }
    pc.last_line = line;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;
  if (set_fill_count[set] != 0xffffU) ++set_fill_count[set];
  const int slot = set * WAYS + way;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    int old_slot = -1;
    for (int w = 0; w < WAYS; ++w) {
      const int i = set * WAYS + w;
      if (resident_valid[i] && resident_lines[i] == old_line) {
        old_slot = i;
        break;
      }
    }
    if (old_slot >= 0) {
      if (resident_prefetched[old_slot] && !resident_used[old_slot])
        remove_evicted_unused(old_line);
      resident_valid[old_slot] = 0;
      resident_prefetched[old_slot] = 0;
      resident_used[old_slot] = 0;
    }
    const int old_request = find_request(old_line);
    if (old_request >= 0) requests[old_request].valid = 0;
  }

  resident_lines[slot] = line;
  resident_valid[slot] = 1;
  resident_prefetched[slot] = prefetch ? 1 : 0;
  resident_used[slot] = 0;
  const int request = find_request(line);
  if (request >= 0) requests[request].valid = 0;
}