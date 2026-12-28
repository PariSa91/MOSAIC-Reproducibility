#include "pf_api.h"

namespace {
#define MIN_XOR_SUPPORT 2

constexpr int PC_ENTRIES = 256;
constexpr int PAGE_BUCKETS = 128;
constexpr int PAGE_WAYS = 2;
constexpr int REQUEST_BUCKETS = 256;
constexpr int REQUEST_WAYS = 2;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr uint32_t REQUEST_LIFETIME = 2048;

struct MaskEntry {
  uint64_t mask;
  uint8_t support;
  uint8_t useful;
  uint8_t valid;
};

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  MaskEntry masks[2];
  uint8_t valid;
  uint8_t have_last;
};

// A footprint records offsets seen at least once and at least twice.
struct PageEntry {
  uint64_t tag;
  uint64_t seen;
  uint64_t repeated;
  uint32_t stamp;
  uint8_t valid;
};

struct RequestEntry {
  uint64_t line;
  uint64_t owner_tag;
  uint32_t stamp;
  uint16_t owner_index;
  uint8_t slot;
  uint8_t valid;
};

PcEntry pc_table[PC_ENTRIES];
PageEntry page_table[PAGE_BUCKETS * PAGE_WAYS];
RequestEntry requests[REQUEST_BUCKETS * REQUEST_WAYS];
uint64_t resident_lines[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint32_t clock_load;
uint32_t clock_page;

uint32_t mix32(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int pc_index(uint64_t ip) {
  return static_cast<int>(mix32(ip) & (PC_ENTRIES - 1));
}

int page_base(uint64_t tag) {
  return static_cast<int>(mix32(tag) & (PAGE_BUCKETS - 1)) * PAGE_WAYS;
}

PageEntry& get_page(uint64_t tag) {
  const int base = page_base(tag);
  int victim = base;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageEntry& p = page_table[base + w];
    if (p.valid && p.tag == tag) {
      p.stamp = clock_page;
      return p;
    }
    if (!p.valid || (page_table[victim].valid &&
        static_cast<uint32_t>(clock_page - p.stamp) >
        static_cast<uint32_t>(clock_page - page_table[victim].stamp)))
      victim = base + w;
  }
  PageEntry& p = page_table[victim];
  memset(&p, 0, sizeof(p));
  p.valid = 1;
  p.tag = tag;
  p.stamp = clock_page;
  return p;
}

bool page_has_repeated(uint64_t line) {
  const uint64_t tag = line >> 6;
  const uint64_t bit = 1ULL << (line & 63U);
  const int base = page_base(tag);
  for (int w = 0; w < PAGE_WAYS; ++w) {
    const PageEntry& p = page_table[base + w];
    if (p.valid && p.tag == tag) return (p.repeated & bit) != 0;
  }
  return false;
}

int request_base(uint64_t line) {
  const uint64_t h = line * 11400714819323198485ULL;
  return static_cast<int>((h >> 56) & (REQUEST_BUCKETS - 1)) * REQUEST_WAYS;
}

int find_request(uint64_t line) {
  const int base = request_base(line);
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    RequestEntry& r = requests[base + w];
    if (r.valid && static_cast<uint32_t>(clock_load - r.stamp) > REQUEST_LIFETIME)
      r.valid = 0;
    if (r.valid && r.line == line) return base + w;
  }
  return -1;
}

void remember_request(uint64_t line, int owner, int slot) {
  const int base = request_base(line);
  int victim = base;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    const int i = base + w;
    RequestEntry& r = requests[i];
    if (r.valid && static_cast<uint32_t>(clock_load - r.stamp) > REQUEST_LIFETIME)
      r.valid = 0;
    if (r.valid && r.line == line) {
      victim = i;
      break;
    }
    if (!r.valid) {
      victim = i;
      break;
    }
    if (static_cast<uint32_t>(clock_load - r.stamp) >
        static_cast<uint32_t>(clock_load - requests[victim].stamp))
      victim = i;
  }
  RequestEntry& r = requests[victim];
  r.line = line;
  r.owner_index = static_cast<uint16_t>(owner);
  r.owner_tag = pc_table[owner].tag;
  r.slot = static_cast<uint8_t>(slot);
  r.stamp = clock_load;
  r.valid = 1;
}

bool line_is_resident(uint64_t line) {
  const int base = static_cast<int>(line & 63U) * WAYS;
  for (int w = 0; w < WAYS; ++w) {
    const int i = base + w;
    if (resident_valid[i] && resident_lines[i] == line) return true;
  }
  return false;
}

void train_mask(PcEntry& p, uint64_t mask) {
  if (mask == 0) return;
  for (int i = 0; i < 2; ++i) {
    MaskEntry& m = p.masks[i];
    if (m.valid && m.mask == mask) {
      if (m.support < 15) ++m.support;
      return;
    }
  }
  int victim = -1;
  for (int i = 0; i < 2; ++i) {
    if (!p.masks[i].valid) {
      victim = i;
      break;
    }
    if (victim < 0 || p.masks[i].support < p.masks[victim].support)
      victim = i;
  }
  MaskEntry& m = p.masks[victim];
  if (!m.valid || m.support <= 1) {
    m.mask = mask;
    m.support = 1;
    m.useful = 0;
    m.valid = 1;
  } else {
    --m.support;
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(page_table, 0, sizeof(page_table));
  memset(requests, 0, sizeof(requests));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  clock_load = 0;
  clock_page = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;
  ++clock_load;
  ++clock_page;

  const int matched = find_request(line);
  if (matched >= 0) {
    RequestEntry& r = requests[matched];
    if (useful_prefetch && r.owner_index < PC_ENTRIES) {
      PcEntry& owner = pc_table[r.owner_index];
      if (owner.valid && owner.tag == r.owner_tag && r.slot < 2) {
        MaskEntry& m = owner.masks[r.slot];
        if (m.valid && m.useful < 15) ++m.useful;
      }
    }
    r.valid = 0;
  }

  const uint64_t page_tag = line >> 6;
  const uint64_t offset_bit = 1ULL << (line & 63U);
  PageEntry& page = get_page(page_tag);
  if (page.seen & offset_bit) page.repeated |= offset_bit;
  page.seen |= offset_bit;

  const int idx = pc_index(ip);
  PcEntry& pc = pc_table[idx];
  if (!pc.valid || pc.tag != ip) {
    memset(&pc, 0, sizeof(pc));
    pc.valid = 1;
    pc.tag = ip;
  }
  if (pc.have_last && pc.last_line != line)
    train_mask(pc, pc.last_line ^ line);

  int best = -1;
  uint64_t target = 0;
  int best_score = -1;
  for (int i = 0; i < 2; ++i) {
    const MaskEntry& m = pc.masks[i];
    if (!m.valid || m.support < MIN_XOR_SUPPORT) continue;
    const uint64_t candidate = line ^ m.mask;
    // The XOR relation proposes the address; recurrent page-footprint evidence
    // must independently confirm that the target offset is part of this page's
    // repeatedly used spatial footprint.
    if ((candidate >> 6) != page_tag || candidate == line) continue;
    if (!page_has_repeated(candidate)) continue;
    if (line_is_resident(candidate) || find_request(candidate) >= 0) continue;
    const int score = 2 * static_cast<int>(m.support) +
                      static_cast<int>(m.useful);
    if (score > best_score) {
      best_score = score;
      best = i;
      target = candidate;
    }
  }

  if (best >= 0) {
    const MaskEntry& m = pc.masks[best];
    // Unvalidated candidates stay in L2; validated relations may use L1.
    const int fill_l1 = (m.useful >= 1 && m.support >= 3) ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) != 0)
      remember_request(target, idx, best);
  }

  pc.last_line = line;
  pc.have_last = 1;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)prefetch;
  (void)evicted_addr;
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;
  const int i = set * WAYS + way;
  resident_lines[i] = line;
  resident_valid[i] = 1;
}