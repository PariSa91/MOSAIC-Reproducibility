#include "pf_api.h"

namespace {
#define STRIDE_DEGREE 6
#define PAGE_MIN_EVIDENCE 3
#define PAGE_DECAY_INTERVAL 16

#define TRANSITION_WEIGHT 2
#define TRANSITION_DECAY_LOADS 128

constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int PC_ENTRIES = 256;
constexpr int PAGE_BUCKETS = 48;
constexpr int PAGE_WAYS = 2;
constexpr int REQUEST_BUCKETS = 128;
constexpr int REQUEST_WAYS = 2;
constexpr uint32_t ACCEPTED_LIFETIME = 512;
constexpr uint32_t REFUSED_RETRY_LOADS = 8;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  uint64_t xor_mask;
  int64_t stride;
  uint8_t stride_support;
  uint8_t xor_support;
  uint8_t valid;
  uint8_t have_last;
};

struct PageEntry {
  uint64_t tag;
  uint32_t touched;
  uint8_t evidence[64];
  uint8_t decay_count;
  uint8_t valid;
};

struct RequestEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t valid;
  uint8_t accepted;
};

struct Candidate {
  uint64_t line;
  int score;
  uint8_t sources;
  uint8_t l1;
  uint8_t valid;
};

PcEntry pc_table[PC_ENTRIES];
PageEntry page_table[PAGE_BUCKETS * PAGE_WAYS];
RequestEntry request_table[REQUEST_BUCKETS * REQUEST_WAYS];
uint64_t resident_lines[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint8_t resident_prefetched[SETS * WAYS];
uint8_t resident_used[SETS * WAYS];
uint32_t load_clock;
uint8_t offset_transition[8][64];
uint8_t last_offset_group;
uint8_t have_last_offset_group;
uint32_t transition_age;

uint32_t mix32(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int page_bucket(uint64_t tag) {
  return static_cast<int>(mix32(tag) % PAGE_BUCKETS);
}

PageEntry* find_page(uint64_t tag) {
  const int base = page_bucket(tag) * PAGE_WAYS;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageEntry& p = page_table[base + w];
    if (p.valid && p.tag == tag) return &p;
  }
  return nullptr;
}

PageEntry& get_page(uint64_t tag) {
  const int base = page_bucket(tag) * PAGE_WAYS;
  int victim = base;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageEntry& p = page_table[base + w];
    if (p.valid && p.tag == tag) {
      p.touched = load_clock;
      return p;
    }
    if (!p.valid) {
      victim = base + w;
      break;
    }
    if (static_cast<uint32_t>(load_clock - p.touched) >
        static_cast<uint32_t>(load_clock - page_table[victim].touched))
      victim = base + w;
  }
  PageEntry& p = page_table[victim];
  memset(&p, 0, sizeof(p));
  p.valid = 1;
  p.tag = tag;
  p.touched = load_clock;
  return p;
}

int request_bucket(uint64_t line) {
  return static_cast<int>((line * 11400714819323198485ULL >> 57) &
                          (REQUEST_BUCKETS - 1));
}

int find_request(uint64_t line) {
  const int base = request_bucket(line) * REQUEST_WAYS;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    RequestEntry& r = request_table[base + w];
    const uint32_t lifetime = r.accepted ? ACCEPTED_LIFETIME : REFUSED_RETRY_LOADS;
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
    RequestEntry& r = request_table[i];
    const uint32_t lifetime = r.accepted ? ACCEPTED_LIFETIME : REFUSED_RETRY_LOADS;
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
        static_cast<uint32_t>(load_clock - request_table[victim].stamp))
      victim = i;
  }
  RequestEntry& r = request_table[victim];
  r.line = line;
  r.stamp = load_clock;
  r.valid = 1;
  r.accepted = accepted ? 1 : 0;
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

void add_candidate(Candidate* candidates, int& count, uint64_t line,
                   int score, uint8_t source, bool l1) {
  for (int i = 0; i < count; ++i) {
    if (candidates[i].line != line) continue;
    candidates[i].score += score;
    candidates[i].sources = static_cast<uint8_t>(candidates[i].sources | source);
    if (l1) candidates[i].l1 = 1;
    if ((candidates[i].sources & 3U) == 3U) {
      candidates[i].score += 8;
      candidates[i].l1 = 1;
    }
    return;
  }
  if (count >= 8) return;
  Candidate& c = candidates[count++];
  c.line = line;
  c.score = score;
  c.sources = source;
  c.l1 = l1 ? 1 : 0;
  c.valid = 1;
}

void invalidate_unused_prefetch(uint64_t line) {
  PageEntry* p = find_page(line >> 6);
  if (!p) return;
  p->evidence[line & 63U] = 0;
}

void train_page_offset(PageEntry& p, uint8_t offset) {
  if (++p.decay_count >= PAGE_DECAY_INTERVAL) {
    p.decay_count = 0;
    for (int i = 0; i < 64; ++i) p.evidence[i] >>= 1;
  }
  if (p.evidence[offset] < 15) ++p.evidence[offset];
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(page_table, 0, sizeof(page_table));
  memset(request_table, 0, sizeof(request_table));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(resident_prefetched, 0, sizeof(resident_prefetched));
  memset(resident_used, 0, sizeof(resident_used));
  memset(offset_transition, 0, sizeof(offset_transition));
  last_offset_group = 0;
  have_last_offset_group = 0;
  transition_age = 0;
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63U);
  const uint8_t offset_group = static_cast<uint8_t>(offset >> 3);
  if (have_last_offset_group && last_offset_group != offset_group) {
    uint8_t& count = offset_transition[last_offset_group][offset];
    if (count < 15) ++count;
  }
  last_offset_group = offset_group;
  have_last_offset_group = 1;
  if (++transition_age >= TRANSITION_DECAY_LOADS) {
    transition_age = 0;
    for (int group = 0; group < 8; ++group)
      for (int off = 0; off < 64; ++off)
        offset_transition[group][off] >>= 1;
  }

  const int pending = find_request(line);
  if (pending >= 0) request_table[pending].valid = 0;
  if (useful_prefetch) {
    const int base = static_cast<int>(line & (SETS - 1)) * WAYS;
    for (int w = 0; w < WAYS; ++w) {
      const int i = base + w;
      if (resident_valid[i] && resident_lines[i] == line && resident_prefetched[i])
        resident_used[i] = 1;
    }
  }

  PageEntry& page = get_page(page_tag);
  train_page_offset(page, offset);

  Candidate candidates[8];
  memset(candidates, 0, sizeof(candidates));
  int candidate_count = 0;

  // The page-local demand record supplies a spatial prior for likely targets.
  int cohort_added = 0;
  for (int pass = 0; pass < 2; ++pass) {
    int best_offset = -1;
    int best_evidence = PAGE_MIN_EVIDENCE - 1;
    for (int off = 0; off < 64; ++off) {
      if (off == offset || page.evidence[off] < PAGE_MIN_EVIDENCE) continue;
      bool already = false;
      for (int i = 0; i < candidate_count; ++i)
        if (candidates[i].line == ((page_tag << 6) | static_cast<uint64_t>(off)))
          already = true;
      if (!already && page.evidence[off] > best_evidence) {
        best_evidence = page.evidence[off];
        best_offset = off;
      }
    }
    if (best_offset < 0) break;
    const uint64_t target = (page_tag << 6) | static_cast<uint64_t>(best_offset);
    const int score = 2 * static_cast<int>(page.evidence[best_offset]) +
        TRANSITION_WEIGHT * static_cast<int>(offset_transition[offset_group][best_offset]);
    add_candidate(candidates, candidate_count, target, score, 1U,
                  page.evidence[best_offset] >= 6);
    ++cohort_added;
  }
  (void)cohort_added;

  const int pi = static_cast<int>(mix32(ip) & (PC_ENTRIES - 1));
  PcEntry& pc = pc_table[pi];
  if (!pc.valid || pc.tag != ip) {
    memset(&pc, 0, sizeof(pc));
    pc.valid = 1;
    pc.tag = ip;
  }

  if (pc.have_last && pc.last_line != line) {
    const int64_t observed_stride = static_cast<int64_t>(line) -
                                    static_cast<int64_t>(pc.last_line);
    if (observed_stride != 0 && observed_stride == pc.stride) {
      if (pc.stride_support < 15) ++pc.stride_support;
    } else {
      pc.stride = observed_stride;
      pc.stride_support = observed_stride ? 1 : 0;
    }

    const uint64_t observed_mask = pc.last_line ^ line;
    if (observed_mask != 0 && observed_mask == pc.xor_mask) {
      if (pc.xor_support < 15) ++pc.xor_support;
    } else {
      pc.xor_mask = observed_mask;
      pc.xor_support = observed_mask ? 1 : 0;
    }
  }

  // A recurring PC-local XOR transform contributes a second, independent target.
  if (pc.xor_support >= 3 && pc.xor_mask != 0) {
    const uint64_t target = line ^ pc.xor_mask;
    if (target != line) {
      PageEntry* target_page = find_page(target >> 6);
      const uint8_t target_offset = static_cast<uint8_t>(target & 63U);
      const bool spatial_support = target_page &&
          target_page->evidence[target_offset] >= PAGE_MIN_EVIDENCE;
      const int score = 4 + static_cast<int>(pc.xor_support) +
                        (spatial_support ? 3 * target_page->evidence[target_offset] : 0) +
                        TRANSITION_WEIGHT * static_cast<int>(offset_transition[offset_group][target_offset]);
      add_candidate(candidates, candidate_count, target, score, 2U,
                    spatial_support && target_page->evidence[target_offset] >= 6);
    }
  }

  // Issue the jointly ranked spatial/transform targets first.
  for (int issued = 0; issued < 2; ++issued) {
    int best = -1;
    for (int i = 0; i < candidate_count; ++i) {
      Candidate& c = candidates[i];
      if (!c.valid || line_is_resident(c.line) || find_request(c.line) >= 0)
        continue;
      if (best < 0 || c.score > candidates[best].score) best = i;
    }
    if (best < 0) break;
    Candidate& c = candidates[best];
    issue_prefetch(c.line, c.l1 ? 1 : 0);
    c.valid = 0;
  }

  // Keep the established per-PC stride signal active alongside the joint decision.
  if (pc.stride_support >= 2 && pc.stride != 0) {
    for (int d = 1; d <= STRIDE_DEGREE; ++d) {
      const int64_t signed_target = static_cast<int64_t>(line) + pc.stride * d;
      if (signed_target < 0) break;
      const uint64_t target = static_cast<uint64_t>(signed_target);
      if ((target >> 6) != (line >> 6)) break;
      issue_prefetch(target, 1);
    }
  }

  pc.last_line = line;
  pc.have_last = 1;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;
  const int slot = set * WAYS + way;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    int old_slot = -1;
    const int old_base = set * WAYS;
    for (int w = 0; w < WAYS; ++w) {
      const int i = old_base + w;
      if (resident_valid[i] && resident_lines[i] == old_line) {
        old_slot = i;
        break;
      }
    }
    if (old_slot >= 0) {
      if (resident_prefetched[old_slot] && !resident_used[old_slot])
        invalidate_unused_prefetch(old_line);
      resident_valid[old_slot] = 0;
      resident_prefetched[old_slot] = 0;
      resident_used[old_slot] = 0;
    }
    const int old_request = find_request(old_line);
    if (old_request >= 0) request_table[old_request].valid = 0;
  }

  resident_lines[slot] = line;
  resident_valid[slot] = 1;
  resident_prefetched[slot] = prefetch ? 1 : 0;
  resident_used[slot] = 0;
  const int request = find_request(line);
  if (request >= 0) request_table[request].valid = 0;
}