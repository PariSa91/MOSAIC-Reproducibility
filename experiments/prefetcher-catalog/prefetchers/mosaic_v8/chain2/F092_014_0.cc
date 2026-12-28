#include "pf_api.h"

namespace {
#define STRIDE_AHEAD 4
#define ISSUE_THRESHOLD 4

constexpr int PC_ENTRIES = 256;
constexpr int PAGE_BUCKETS = 48;
constexpr int PAGE_WAYS = 2;
constexpr int TRANSITION_ROWS = 256;
constexpr int TRANSITION_WAYS = 2;
constexpr int REQUEST_BUCKETS = 128;
constexpr int REQUEST_WAYS = 2;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr uint32_t ACCEPTED_LIFETIME = 512;
constexpr uint32_t REFUSED_LIFETIME = 8;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  uint64_t xor_mask;
  int64_t stride;
  uint8_t valid;
  uint8_t have_last;
  uint8_t xor_support;
  uint8_t stride_support;
  uint8_t xor_good;
  uint8_t stride_good;
};

struct PageEntry {
  uint64_t tag;
  uint32_t stamp;
  uint8_t history[4];
  uint8_t count;
  uint8_t next;
  uint8_t valid;
};

struct Transition {
  uint8_t target;
  uint8_t count;
  uint8_t useful;
  uint8_t valid;
};

// flags: bit 0 valid, bit 1 accepted, bit 2 filled in L1.
struct RequestEntry {
  uint64_t line;
  uint32_t stamp;
  uint32_t owner_tag_hash;
  uint16_t owner_index;
  uint8_t slot;
  uint8_t kind;
  uint8_t flags;
};

struct Candidate {
  uint64_t line;
  int score;
  uint16_t owner_index;
  uint8_t slot;
  uint8_t kind;
  uint8_t sources;
  uint8_t valid;
};

PcEntry pc_table[PC_ENTRIES];
PageEntry page_table[PAGE_BUCKETS * PAGE_WAYS];
Transition transitions[TRANSITION_ROWS][TRANSITION_WAYS];
RequestEntry requests[REQUEST_BUCKETS * REQUEST_WAYS];
uint64_t resident_lines[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint8_t set_heat[SETS];
uint32_t load_clock;
uint32_t fill_clock;

uint32_t hash32(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  x *= 0xc4ceb9fe1a85ec53ULL;
  x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int pc_index(uint64_t ip) {
  return static_cast<int>(hash32(ip) & (PC_ENTRIES - 1));
}

int page_bucket(uint64_t tag) {
  return static_cast<int>(hash32(tag) % PAGE_BUCKETS);
}

int request_bucket(uint64_t line) {
  return static_cast<int>((line * 11400714819323198485ULL >> 57) &
                           (REQUEST_BUCKETS - 1));
}

int transition_key(uint8_t offset, uint8_t pressure_class) {
  return (static_cast<int>(pressure_class & 3U) << 6) | (offset & 63U);
}

void add_set_heat(int set, int amount) {
  if (set < 0 || set >= SETS) return;
  const int value = static_cast<int>(set_heat[set]) + amount;
  set_heat[set] = static_cast<uint8_t>(value > 255 ? 255 : value);
}

uint8_t pressure_class_for(int set) {
  const int band = set >> 4;
  int sum = 0;
  for (int s = band * 16; s < band * 16 + 16; ++s) sum += set_heat[s];
  if (sum < 12) return 0;
  if (sum < 40) return 1;
  if (sum < 96) return 2;
  return 3;
}

PageEntry& get_page(uint64_t tag) {
  const int base = page_bucket(tag) * PAGE_WAYS;
  int victim = base;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageEntry& p = page_table[base + w];
    if (p.valid && p.tag == tag) {
      p.stamp = load_clock;
      return p;
    }
    if (!p.valid || static_cast<uint32_t>(load_clock - p.stamp) >
                     static_cast<uint32_t>(load_clock - page_table[victim].stamp))
      victim = base + w;
  }
  PageEntry& p = page_table[victim];
  memset(&p, 0, sizeof(p));
  p.valid = 1;
  p.tag = tag;
  p.stamp = load_clock;
  return p;
}

bool line_is_resident(uint64_t line) {
  const int base = static_cast<int>(line & (SETS - 1)) * WAYS;
  for (int w = 0; w < WAYS; ++w) {
    const int i = base + w;
    if (resident_valid[i] && resident_lines[i] == line) return true;
  }
  return false;
}

bool request_expired(const RequestEntry& r) {
  const uint32_t life = (r.flags & 2U) ? ACCEPTED_LIFETIME : REFUSED_LIFETIME;
  return static_cast<uint32_t>(load_clock - r.stamp) > life;
}

int find_request(uint64_t line) {
  const int base = request_bucket(line) * REQUEST_WAYS;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    RequestEntry& r = requests[base + w];
    if ((r.flags & 1U) && request_expired(r)) r.flags = 0;
    if ((r.flags & 1U) && r.line == line) return base + w;
  }
  return -1;
}

void remember_request(uint64_t line, bool accepted, uint8_t kind,
                      uint16_t owner_index, uint8_t slot, uint32_t owner_hash) {
  const int base = request_bucket(line) * REQUEST_WAYS;
  int victim = base;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    const int i = base + w;
    RequestEntry& r = requests[i];
    if ((r.flags & 1U) && request_expired(r)) r.flags = 0;
    if ((r.flags & 1U) && r.line == line) {
      victim = i;
      break;
    }
    if (!(r.flags & 1U)) {
      victim = i;
      break;
    }
    if (static_cast<uint32_t>(load_clock - r.stamp) >
        static_cast<uint32_t>(load_clock - requests[victim].stamp)) victim = i;
  }
  RequestEntry& r = requests[victim];
  r.line = line;
  r.stamp = load_clock;
  r.kind = kind;
  r.owner_index = owner_index;
  r.slot = slot;
  r.owner_tag_hash = owner_hash;
  r.flags = static_cast<uint8_t>(1U | (accepted ? 2U : 0U));
}

void train_transition(uint8_t source_key, uint8_t target) {
  Transition* row = transitions[source_key];
  int victim = 0;
  for (int i = 0; i < TRANSITION_WAYS; ++i) {
    Transition& e = row[i];
    if (e.valid && e.target == target) {
      if (e.count < 15) ++e.count;
      return;
    }
    if (!e.valid) {
      e.target = target;
      e.count = 1;
      e.useful = 0;
      e.valid = 1;
      return;
    }
    if (e.count < row[victim].count) victim = i;
  }
  for (int i = 0; i < TRANSITION_WAYS; ++i)
    if (row[i].count) --row[i].count;
  if (row[victim].count == 0) {
    row[victim].target = target;
    row[victim].count = 1;
    row[victim].useful = 0;
    row[victim].valid = 1;
  }
}

void add_candidate(Candidate* cands, int& count, uint64_t line, int score,
                   uint8_t kind, uint16_t owner_index, uint8_t slot,
                   uint32_t owner_hash, uint8_t source_bit) {
  if (score <= 0) return;
  for (int i = 0; i < count; ++i) {
    if (cands[i].line == line) {
      cands[i].score += score;
      cands[i].sources = static_cast<uint8_t>(cands[i].sources | source_bit);
      if (score > cands[i].score - score) {
        cands[i].kind = kind;
        cands[i].owner_index = owner_index;
        cands[i].slot = slot;
        cands[i].valid = cands[i].valid;
      }
      return;
    }
  }
  if (count >= 12) return;
  Candidate& c = cands[count++];
  c.line = line;
  c.score = score;
  c.kind = kind;
  c.owner_index = owner_index;
  c.slot = slot;
  c.sources = source_bit;
  c.valid = 1;
  (void)owner_hash;
}

void credit_request(const RequestEntry& r) {
  if (r.kind == 1 && r.owner_index < PC_ENTRIES) {
    PcEntry& p = pc_table[r.owner_index];
    if (p.valid && hash32(p.tag) == r.owner_tag_hash && p.xor_good < 15)
      ++p.xor_good;
  } else if (r.kind == 2 && r.owner_index < PC_ENTRIES) {
    PcEntry& p = pc_table[r.owner_index];
    if (p.valid && hash32(p.tag) == r.owner_tag_hash && p.stride_good < 15)
      ++p.stride_good;
  } else if (r.kind == 3 && r.owner_index < TRANSITION_ROWS && r.slot < TRANSITION_WAYS) {
    Transition& t = transitions[r.owner_index][r.slot];
    if (t.valid && t.useful < 15) ++t.useful;
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(page_table, 0, sizeof(page_table));
  memset(transitions, 0, sizeof(transitions));
  memset(requests, 0, sizeof(requests));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(set_heat, 0, sizeof(set_heat));
  load_clock = 0;
  fill_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63U);
  ++load_clock;
  if ((load_clock & 63U) == 0) {
    for (int s = 0; s < SETS; ++s)
      if (set_heat[s]) --set_heat[s];
  }
  const int set = static_cast<int>(line & (SETS - 1));
  add_set_heat(set, cache_hit ? 0 : 2);

  const int matched = find_request(line);
  if (matched >= 0) {
    RequestEntry& r = requests[matched];
    if (useful_prefetch) credit_request(r);
    r.flags = 0;
  }

  const uint8_t pressure_class = pressure_class_for(set);
  const uint8_t context = static_cast<uint8_t>(transition_key(offset, pressure_class));
  PageEntry& page = get_page(page_tag);
  for (int i = 0; i < page.count; ++i) {
    const uint8_t source = page.history[i];
    bool duplicate = false;
    for (int j = 0; j < i; ++j)
      if (page.history[j] == source) duplicate = true;
    if (!duplicate && (source & 63U) != offset)
      train_transition(source, offset);
  }

  const int pi = pc_index(ip);
  PcEntry& pc = pc_table[pi];
  if (!pc.valid || pc.tag != ip) {
    memset(&pc, 0, sizeof(pc));
    pc.valid = 1;
    pc.tag = ip;
  }

  Candidate candidates[12];
  memset(candidates, 0, sizeof(candidates));
  int candidate_count = 0;
  const uint32_t pc_hash = hash32(ip);

  if (pc.have_last && pc.last_line != line) {
    const int64_t observed_stride = static_cast<int64_t>(line) -
                                    static_cast<int64_t>(pc.last_line);
    if (observed_stride == pc.stride && observed_stride != 0) {
      if (pc.stride_support < 15) ++pc.stride_support;
    } else {
      pc.stride = observed_stride;
      pc.stride_support = observed_stride ? 1 : 0;
    }

    const uint64_t mask = pc.last_line ^ line;
    if (mask == pc.xor_mask && pc.xor_support) {
      if (pc.xor_support < 15) ++pc.xor_support;
    } else {
      pc.xor_mask = mask;
      pc.xor_support = 1;
    }
  }

  if (pc.stride_support >= 2 && pc.stride != 0) {
    for (int d = 1; d <= STRIDE_AHEAD; ++d) {
      const int64_t target_signed = static_cast<int64_t>(line) + pc.stride * d;
      if (target_signed < 0) break;
      const uint64_t target = static_cast<uint64_t>(target_signed);
      if ((target >> 6) != (line >> 6)) break;
      const int score = 3 + static_cast<int>(pc.stride_support) +
                        static_cast<int>(pc.stride_good) / 2 - d;
      add_candidate(candidates, candidate_count, target, score, 2,
                    static_cast<uint16_t>(pi), 0, pc_hash, 1U);
    }
  }

  if (pc.xor_support >= 2 && pc.xor_mask) {
    const uint64_t target = line ^ pc.xor_mask;
    if (target != line) {
      const int score = 3 + static_cast<int>(pc.xor_support) +
                        static_cast<int>(pc.xor_good) / 2;
      add_candidate(candidates, candidate_count, target, score, 1,
                    static_cast<uint16_t>(pi), 0, pc_hash, 2U);
    }
  }

  const int row_key = transition_key(offset, pressure_class);
  for (int slot = 0; slot < TRANSITION_WAYS; ++slot) {
    const Transition& t = transitions[row_key][slot];
    if (!t.valid || t.count < 2 || t.target == offset) continue;
    const uint64_t target = (page_tag << 6) | t.target;
    const int score = 2 * static_cast<int>(t.count) +
                      static_cast<int>(t.useful) / 2;
    add_candidate(candidates, candidate_count, target, score, 3,
                  static_cast<uint16_t>(row_key), static_cast<uint8_t>(slot),
                  0, 4U);
  }

  // Keep the joint decision active: overlap earns a bonus, while independent
  // strong signals remain eligible as separate candidates.
  for (int i = 0; i < candidate_count; ++i)
    if ((candidates[i].sources & (candidates[i].sources - 1U)) != 0)
      candidates[i].score += 3;

  for (int issued = 0; issued < 2; ++issued) {
    int best = -1;
    for (int i = 0; i < candidate_count; ++i) {
      Candidate& c = candidates[i];
      if (!c.valid || c.score < ISSUE_THRESHOLD) continue;
      if (line_is_resident(c.line) || find_request(c.line) >= 0) continue;
      if (best < 0 || c.score > candidates[best].score) best = i;
    }
    if (best < 0) break;
    Candidate& c = candidates[best];
    const int target_set = static_cast<int>(c.line & (SETS - 1));
    const bool low_contention = set_heat[target_set] < 8;
    const bool corroborated = (c.sources & (c.sources - 1U)) != 0;
    const int fill_l1 = (corroborated || (c.score >= 8 && low_contention)) ? 1 : 0;
    const bool accepted = prefetch_line(c.line << 6, fill_l1) != 0;
    const uint32_t owner_hash = (c.kind == 1 || c.kind == 2) ? pc_hash : 0;
    remember_request(c.line, accepted, c.kind, c.owner_index, c.slot, owner_hash);
    c.valid = 0;
  }

  pc.last_line = line;
  pc.have_last = 1;
  page.history[page.next] = context;
  page.next = static_cast<uint8_t>((page.next + 1U) & 3U);
  if (page.count < 4) ++page.count;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)prefetch;
  ++fill_clock;
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;
  add_set_heat(set, 1);

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int old_set = static_cast<int>(old_line & (SETS - 1));
    for (int w = 0; w < WAYS; ++w) {
      const int i = old_set * WAYS + w;
      if (resident_valid[i] && resident_lines[i] == old_line)
        resident_valid[i] = 0;
    }
    const int old_request = find_request(old_line);
    if (old_request >= 0) requests[old_request].flags = 0;
  }

  const int slot = set * WAYS + way;
  resident_lines[slot] = line;
  resident_valid[slot] = 1;
  const int request = find_request(line);
  if (request >= 0)
    requests[request].flags = static_cast<uint8_t>(requests[request].flags | 4U);
}