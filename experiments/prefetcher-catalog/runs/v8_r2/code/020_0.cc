#include "pf_api.h"

namespace {
#define REFAULT_HORIZON 24
#define EXPLORE_PERIOD 8

constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int PAGE_BUCKETS = 48;
constexpr int PAGE_WAYS = 2;
constexpr int REQUEST_BUCKETS = 128;
constexpr int REQUEST_WAYS = 2;
constexpr int VICTIM_RECORDS = 256;
constexpr uint32_t ACCEPTED_LIFETIME = 2048;
constexpr uint32_t REFUSED_RETRY_LOADS = 8;
constexpr uint16_t NO_SIGNATURE = 0xffffU;

struct PageEntry {
  uint64_t tag;
  uint32_t touched;
  uint8_t evidence[64];
  uint8_t accesses;
  uint8_t valid;
};

struct RequestEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t signature;
  uint8_t valid;
  uint8_t accepted;
};

struct VictimRecord {
  uint64_t line;
  uint32_t fill_stamp;
  uint16_t signature;
  uint8_t valid;
};

PageEntry page_table[PAGE_BUCKETS * PAGE_WAYS];
RequestEntry request_table[REQUEST_BUCKETS * REQUEST_WAYS];
VictimRecord victim_records[VICTIM_RECORDS];
uint64_t resident_lines[SETS * WAYS];
uint16_t resident_signature[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint8_t resident_prefetched[SETS * WAYS];
uint32_t set_fill_count[SETS];
uint8_t signature_credit[512];
uint8_t signature_tax[512];
uint32_t load_clock;
uint32_t last_decay_clock;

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

void age_signatures() {
  if (static_cast<uint32_t>(load_clock - last_decay_clock) < 512) return;
  last_decay_clock = load_clock;
  for (int i = 0; i < 512; ++i) {
    signature_credit[i] >>= 1;
    signature_tax[i] >>= 1;
  }
}

uint16_t make_signature(uint8_t source_offset, uint8_t target_offset) {
  return static_cast<uint16_t>((source_offset >> 3) * 64U + target_offset);
}

void add_credit(uint16_t signature) {
  if (signature >= 512) return;
  if (signature_credit[signature] < 31) ++signature_credit[signature];
}

void add_tax(uint16_t signature) {
  if (signature >= 512) return;
  if (signature_tax[signature] < 31) ++signature_tax[signature];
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

void remember_request(uint64_t line, uint16_t signature, bool accepted) {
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
  r.signature = signature;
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

bool issue_prefetch(uint64_t line, int fill_l1, uint16_t signature) {
  if (line_is_resident(line) || find_request(line) >= 0) return false;
  const bool accepted = prefetch_line(line << 6, fill_l1) != 0;
  remember_request(line, signature, accepted);
  return accepted;
}

void remember_victim(uint64_t victim_line, uint32_t fill_stamp,
                      uint16_t signature) {
  if (signature >= 512) return;
  int slot = -1;
  for (int i = 0; i < VICTIM_RECORDS; ++i) {
    if (victim_records[i].valid && victim_records[i].line == victim_line) {
      slot = i;
      break;
    }
    if (!victim_records[i].valid && slot < 0) slot = i;
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < VICTIM_RECORDS; ++i) {
      const uint32_t age_i = set_fill_count[victim_records[i].line & (SETS - 1)] -
                             victim_records[i].fill_stamp;
      const uint32_t age_slot = set_fill_count[victim_records[slot].line & (SETS - 1)] -
                                victim_records[slot].fill_stamp;
      if (age_i > age_slot) slot = i;
    }
  }
  victim_records[slot].line = victim_line;
  victim_records[slot].fill_stamp = fill_stamp;
  victim_records[slot].signature = signature;
  victim_records[slot].valid = 1;
}

void check_victim_refault(uint64_t line, bool cache_hit) {
  const int set = static_cast<int>(line & (SETS - 1));
  for (int i = 0; i < VICTIM_RECORDS; ++i) {
    VictimRecord& r = victim_records[i];
    if (!r.valid || r.line != line) continue;
    const uint32_t age = set_fill_count[set] - r.fill_stamp;
    if (!cache_hit && age <= REFAULT_HORIZON) add_tax(r.signature);
    r.valid = 0;
    return;
  }
}

void train_page(PageEntry& p, uint8_t offset) {
  if (++p.accesses == 128) {
    p.accesses = 0;
    for (int i = 0; i < 64; ++i) p.evidence[i] >>= 1;
  }
  if (p.evidence[offset] < 31) ++p.evidence[offset];
}

struct Candidate {
  uint64_t line;
  uint16_t signature;
  int score;
  uint8_t support;
  uint8_t valid;
};
}

void pf_init() {
  memset(page_table, 0, sizeof(page_table));
  memset(request_table, 0, sizeof(request_table));
  memset(victim_records, 0, sizeof(victim_records));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_signature, 0xff, sizeof(resident_signature));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(resident_prefetched, 0, sizeof(resident_prefetched));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(signature_credit, 0, sizeof(signature_credit));
  memset(signature_tax, 0, sizeof(signature_tax));
  load_clock = 0;
  last_decay_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_clock;
  age_signatures();

  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63U);
  const int pending = find_request(line);
  if (pending >= 0) request_table[pending].valid = 0;

  check_victim_refault(line, cache_hit != 0);

  if (useful_prefetch) {
    const int base = static_cast<int>(line & (SETS - 1)) * WAYS;
    for (int w = 0; w < WAYS; ++w) {
      const int i = base + w;
      if (resident_valid[i] && resident_lines[i] == line &&
          resident_prefetched[i]) {
        add_credit(resident_signature[i]);
        break;
      }
    }
  }

  PageEntry& page = get_page(page_tag);
  train_page(page, offset);

  Candidate candidates[64];
  int candidate_count = 0;
  for (int off = 0; off < 64; ++off) {
    if (off == offset || page.evidence[off] == 0) continue;
    const uint64_t target = (page_tag << 6) | static_cast<uint64_t>(off);
    const uint16_t sig = make_signature(offset, static_cast<uint8_t>(off));
    const int credit = signature_credit[sig];
    const int tax = signature_tax[sig];
    const int score = 4 * static_cast<int>(page.evidence[off]) +
                      3 * credit - 5 * tax;
    Candidate& c = candidates[candidate_count++];
    c.line = target;
    c.signature = sig;
    c.score = score;
    c.support = page.evidence[off];
    c.valid = 1;
  }

  const bool explore = (load_clock % EXPLORE_PERIOD) == 0;
  for (int issued = 0; issued < 2; ++issued) {
    int best = -1;
    for (int i = 0; i < candidate_count; ++i) {
      Candidate& c = candidates[i];
      if (!c.valid || line_is_resident(c.line) || find_request(c.line) >= 0)
        continue;
      if (c.score < 0 && !explore) continue;
      if (best < 0 || c.score > candidates[best].score ||
          (c.score == candidates[best].score && c.support > candidates[best].support))
        best = i;
    }
    if (best < 0 && explore) {
      for (int i = 0; i < candidate_count; ++i) {
        Candidate& c = candidates[i];
        if (!c.valid || line_is_resident(c.line) || find_request(c.line) >= 0)
          continue;
        if (best < 0 || c.support > candidates[best].support) best = i;
      }
    }
    if (best < 0) break;

    Candidate& c = candidates[best];
    const int credit = signature_credit[c.signature];
    const int tax = signature_tax[c.signature];
    const bool strong = credit >= 2 && tax <= 1 && c.score >= 8;
    issue_prefetch(c.line, strong ? 1 : 0, c.signature);
    c.valid = 0;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;
  const uint64_t line = addr >> 6;
  const int slot = set * WAYS + way;
  if (set_fill_count[set] != 0xffffffffU) ++set_fill_count[set];

  uint16_t incoming_signature = NO_SIGNATURE;
  const int request = find_request(line);
  if (request >= 0) {
    incoming_signature = request_table[request].signature;
    request_table[request].valid = 0;
  }

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    if (prefetch && incoming_signature < 512)
      remember_victim(old_line, set_fill_count[set], incoming_signature);
    resident_valid[slot] = 0;
    resident_prefetched[slot] = 0;
    resident_signature[slot] = NO_SIGNATURE;
    const int old_request = find_request(old_line);
    if (old_request >= 0) request_table[old_request].valid = 0;
  }

  resident_lines[slot] = line;
  resident_valid[slot] = 1;
  resident_prefetched[slot] = prefetch ? 1 : 0;
  resident_signature[slot] = prefetch ? incoming_signature : NO_SIGNATURE;
}