#include "pf_api.h"

namespace {
// Behavioral parameter: the number of load observations of lead given to a target.
static const int DEADLINE_LEAD_LOADS = 32;
constexpr int SETS = 64, WAYS = 12;
constexpr int PAGE_BUCKETS = 12, PAGE_WAYS = 2, PAGE_ENTRIES = PAGE_BUCKETS * PAGE_WAYS;
constexpr int PC_ENTRIES = 128;
constexpr int REQUEST_BUCKETS = 64, REQUEST_WAYS = 2;
constexpr int STRIDE_DEGREE = 12;
constexpr uint32_t REQUEST_LIFE = 512, REFUSED_RETRY = 8;

struct PageEntry {
  uint64_t tag;
  uint32_t touched;
  uint32_t last[64];
  uint16_t gap[64];
  uint8_t evidence[64], good[64], bad[64];
  uint8_t valid;
};
struct PcEntry {
  uint64_t tag, last_line, xor_mask;
  int64_t stride;
  uint8_t valid, have_last, stride_support, xor_support, utility;
};
struct RequestEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner;
  uint8_t valid, accepted, xor_source;
};
struct Candidate {
  uint64_t line;
  int score;
  uint8_t page_support, xor_support, valid;
};

PageEntry pages[PAGE_ENTRIES];
PcEntry pcs[PC_ENTRIES];
RequestEntry requests[REQUEST_BUCKETS * REQUEST_WAYS];
uint64_t resident[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS], resident_prefetch[SETS * WAYS], resident_used[SETS * WAYS];
uint32_t clock_load;

uint32_t mix32(uint64_t x) {
  x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}
int page_bucket(uint64_t tag) { return static_cast<int>(mix32(tag) % PAGE_BUCKETS); }
PageEntry* find_page(uint64_t tag) {
  int base = page_bucket(tag) * PAGE_WAYS;
  for (int w = 0; w < PAGE_WAYS; ++w)
    if (pages[base + w].valid && pages[base + w].tag == tag) return &pages[base + w];
  return nullptr;
}
PageEntry& get_page(uint64_t tag) {
  int base = page_bucket(tag) * PAGE_WAYS, victim = base;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageEntry& p = pages[base + w];
    if (p.valid && p.tag == tag) { p.touched = clock_load; return p; }
    if (!p.valid) { victim = base + w; break; }
    if (static_cast<uint32_t>(clock_load - p.touched) >
        static_cast<uint32_t>(clock_load - pages[victim].touched)) victim = base + w;
  }
  PageEntry& p = pages[victim];
  memset(&p, 0, sizeof(p)); p.valid = 1; p.tag = tag; p.touched = clock_load;
  return p;
}
int request_bucket(uint64_t line) {
  return static_cast<int>((line * 11400714819323198485ULL >> 58) & (REQUEST_BUCKETS - 1));
}
int find_request(uint64_t line) {
  int base = request_bucket(line) * REQUEST_WAYS;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    RequestEntry& r = requests[base + w];
    uint32_t life = r.accepted ? REQUEST_LIFE : REFUSED_RETRY;
    if (r.valid && static_cast<uint32_t>(clock_load - r.stamp) > life) r.valid = 0;
    if (r.valid && r.line == line) return base + w;
  }
  return -1;
}
void remember_request(uint64_t line, bool accepted, int owner, bool xor_source) {
  int base = request_bucket(line) * REQUEST_WAYS, victim = base;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    int i = base + w; RequestEntry& r = requests[i];
    uint32_t life = r.accepted ? REQUEST_LIFE : REFUSED_RETRY;
    if (r.valid && static_cast<uint32_t>(clock_load - r.stamp) > life) r.valid = 0;
    if (r.valid && r.line == line) { victim = i; break; }
    if (!r.valid) { victim = i; break; }
    if (static_cast<uint32_t>(clock_load - r.stamp) >
        static_cast<uint32_t>(clock_load - requests[victim].stamp)) victim = i;
  }
  RequestEntry& r = requests[victim];
  r.line = line; r.stamp = clock_load; r.owner = static_cast<uint16_t>(owner);
  r.valid = 1; r.accepted = accepted ? 1 : 0; r.xor_source = xor_source ? 1 : 0;
}
bool is_resident(uint64_t line) {
  int base = static_cast<int>(line & (SETS - 1)) * WAYS;
  for (int w = 0; w < WAYS; ++w)
    if (resident_valid[base + w] && resident[base + w] == line) return true;
  return false;
}
bool due(PageEntry& p, int off) {
  if (p.evidence[off] < 2) return false;
  if (p.gap[off] == 0 || p.last[off] == 0) return p.evidence[off] >= 3;
  uint32_t elapsed = clock_load - p.last[off];
  uint32_t interval = p.gap[off];
  return elapsed >= interval || interval - elapsed <= static_cast<uint32_t>(DEADLINE_LEAD_LOADS);
}
void add_candidate(Candidate* c, int& n, uint64_t line, int score, bool page, bool xor_vote) {
  for (int i = 0; i < n; ++i) if (c[i].line == line) {
    c[i].score += score; c[i].page_support |= page ? 1 : 0;
    c[i].xor_support |= xor_vote ? 1 : 0;
    if (c[i].page_support && c[i].xor_support) c[i].score += 10;
    return;
  }
  if (n >= 8) return;
  c[n++] = {line, score, static_cast<uint8_t>(page), static_cast<uint8_t>(xor_vote), 1};
}
bool issue(uint64_t line, int fill_l1, int owner, bool xor_source) {
  if (is_resident(line) || find_request(line) >= 0) return false;
  bool accepted = prefetch_line(line << 6, fill_l1) != 0;
  remember_request(line, accepted, owner, xor_source);
  return accepted;
}
void train_offset(PageEntry& p, int off) {
  if (p.last[off] != 0) {
    uint32_t delta = clock_load - p.last[off];
    if (delta > 65535) delta = 65535;
    if (p.gap[off] == 0) p.gap[off] = static_cast<uint16_t>(delta);
    else p.gap[off] = static_cast<uint16_t>((3U * p.gap[off] + delta) / 4U);
  }
  p.last[off] = clock_load;
  if (p.evidence[off] < 15) ++p.evidence[off];
}
void penalize_eviction(uint64_t line) {
  PageEntry* p = find_page(line >> 6);
  if (p) { int off = static_cast<int>(line & 63U); if (p->bad[off] < 15) ++p->bad[off]; }
}
}

void pf_init() {
  memset(pages, 0, sizeof(pages)); memset(pcs, 0, sizeof(pcs));
  memset(requests, 0, sizeof(requests)); memset(resident, 0, sizeof(resident));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(resident_prefetch, 0, sizeof(resident_prefetch));
  memset(resident_used, 0, sizeof(resident_used)); clock_load = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit; (void)type; ++clock_load;
  uint64_t line = addr >> 6, page_tag = line >> 6;
  int off = static_cast<int>(line & 63U);
  int pending = find_request(line);
  if (pending >= 0) {
    RequestEntry& r = requests[pending];
    if (useful_prefetch) {
      PageEntry* p = find_page(line >> 6);
      if (p && p->good[off] < 15) ++p->good[off];
      if (r.xor_source && r.owner < PC_ENTRIES && pcs[r.owner].utility < 15) ++pcs[r.owner].utility;
    } else if (r.accepted) {
      PageEntry* p = find_page(line >> 6);
      if (p && p->bad[off] < 15) ++p->bad[off];
      if (r.xor_source && r.owner < PC_ENTRIES && pcs[r.owner].utility > 0) --pcs[r.owner].utility;
    }
    r.valid = 0;
  }
  if (useful_prefetch) {
    int base = static_cast<int>(line & (SETS - 1)) * WAYS;
    for (int w = 0; w < WAYS; ++w) {
      int i = base + w;
      if (resident_valid[i] && resident[i] == line && resident_prefetch[i]) resident_used[i] = 1;
    }
  }

  PageEntry& page = get_page(page_tag);
  Candidate candidates[8] = {};
  int count = 0;
  // Page-local demand recurrence is ranked by how close its learned interval is to due.
  for (int pass = 0; pass < 2; ++pass) {
    int best = -1, best_score = -100000;
    for (int o = 0; o < 64; ++o) {
      if (o == off || !due(page, o)) continue;
      uint64_t target = (page_tag << 6) | static_cast<uint64_t>(o);
      if (is_resident(target) || find_request(target) >= 0) continue;
      uint32_t elapsed = page.last[o] ? clock_load - page.last[o] : 0;
      int closeness = page.gap[o] ? static_cast<int>(std::min<uint32_t>(DEADLINE_LEAD_LOADS,
                              elapsed >= page.gap[o] ? DEADLINE_LEAD_LOADS :
                              DEADLINE_LEAD_LOADS - (page.gap[o] - elapsed))) : 0;
      int score = 3 * page.evidence[o] + 2 * page.good[o] - 3 * page.bad[o] + closeness;
      if (score > best_score) { best_score = score; best = o; }
    }
    if (best < 0) break;
    uint64_t target = (page_tag << 6) | static_cast<uint64_t>(best);
    add_candidate(candidates, count, target, best_score, true, false);
    // Exclude the selected target from the second pass without suppressing later calls.
    page.bad[best] = page.bad[best];
    for (int j = 0; j < 64; ++j) {
      uint64_t t = (page_tag << 6) | static_cast<uint64_t>(j);
      if (t == target) { page.evidence[j] = page.evidence[j]; }
    }
    // Marking is local: remove this candidate from further selection below.
    for (int o = 0; o < 64; ++o) if (o == best) page.last[o] = page.last[o];
    // The following scan excludes already-added lines.
    if (pass == 0) {
      for (int o = 0; o < 64; ++o) {
        uint64_t t = (page_tag << 6) | static_cast<uint64_t>(o);
        if (t == target) page.evidence[o] |= 0x80;
      }
    }
  }
  // Clear temporary selection bits; evidence saturates below 16, so bit 7 is reserved.
  for (int o = 0; o < 64; ++o) page.evidence[o] &= 0x7f;

  int pi = static_cast<int>(mix32(ip) & (PC_ENTRIES - 1));
  PcEntry& pc = pcs[pi];
  if (!pc.valid || pc.tag != ip) { memset(&pc, 0, sizeof(pc)); pc.valid = 1; pc.tag = ip; pc.utility = 4; }
  if (pc.have_last && pc.last_line != line) {
    int64_t s = static_cast<int64_t>(line) - static_cast<int64_t>(pc.last_line);
    if (s != 0 && s == pc.stride) { if (pc.stride_support < 15) ++pc.stride_support; }
    else { pc.stride = s; pc.stride_support = s ? 1 : 0; }
    uint64_t mask = pc.last_line ^ line;
    if (mask && mask == pc.xor_mask) { if (pc.xor_support < 15) ++pc.xor_support; }
    else { pc.xor_mask = mask; pc.xor_support = mask ? 1 : 0; }
  }

  // XOR is a corroborating vote only when the transformed target has page recurrence evidence.
  if (pc.xor_support >= 2 && pc.xor_mask) {
    uint64_t target = line ^ pc.xor_mask;
    PageEntry* tp = find_page(target >> 6);
    int toff = static_cast<int>(target & 63U);
    if (tp && due(*tp, toff)) {
      int score = 4 * pc.xor_support + 2 * pc.utility + 2 * tp->evidence[toff] - 2 * tp->bad[toff];
      add_candidate(candidates, count, target, score, true, true);
    }
  }

  for (int issued = 0; issued < 3; ++issued) {
    int best = -1;
    for (int i = 0; i < count; ++i) {
      Candidate& c = candidates[i];
      if (!c.valid || is_resident(c.line) || find_request(c.line) >= 0) continue;
      if (best < 0 || c.score > candidates[best].score) best = i;
    }
    if (best < 0) break;
    Candidate& c = candidates[best];
    int fill_l1 = (c.page_support && c.score >= 16) ? 1 : 0;
    issue(c.line, fill_l1, pi, c.xor_support != 0);
    c.valid = 0;
  }

  // Keep the IP-stride path active; the deadline and joint candidate policy supplements it.
  if (pc.stride_support >= 2 && pc.stride != 0) {
    for (int d = 1; d <= STRIDE_DEGREE; ++d) {
      int64_t signed_target = static_cast<int64_t>(line) + pc.stride * d;
      if (signed_target < 0) break;
      uint64_t target = static_cast<uint64_t>(signed_target);
      if ((target >> 6) != (line >> 6)) break;
      issue(target, 1, pi, false);
    }
  }
  pc.last_line = line; pc.have_last = 1;
  train_offset(page, off);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;
  uint64_t line = addr >> 6; int slot = set * WAYS + way;
  if (evicted_addr != 0) {
    uint64_t old = evicted_addr >> 6;
    for (int w = 0; w < WAYS; ++w) {
      int i = set * WAYS + w;
      if (resident_valid[i] && resident[i] == old) {
        if (resident_prefetch[i] && !resident_used[i]) penalize_eviction(old);
        resident_valid[i] = resident_prefetch[i] = resident_used[i] = 0;
        break;
      }
    }
    int r = find_request(old); if (r >= 0) requests[r].valid = 0;
  }
  resident[slot] = line; resident_valid[slot] = 1;
  resident_prefetch[slot] = prefetch ? 1 : 0; resident_used[slot] = 0;
  // Keep request history until demand feedback can train the joint signal.
}