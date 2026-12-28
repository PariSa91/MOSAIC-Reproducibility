#include "pf_api.h"

namespace {
#define XOR_MIN_SUPPORT 3

constexpr int PC_ENTRIES = 256;
constexpr int MASKS_PER_PC = 2;
constexpr int REQUEST_ENTRIES = 512;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr uint32_t REQUEST_LIFETIME = 4096;

struct MaskEntry {
  uint64_t mask;
  uint8_t support;
  uint8_t good;
  uint8_t bad;
  uint8_t utility;
  uint8_t valid;
};

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  uint8_t valid;
  uint8_t have_last;
  uint8_t issue_clock;
  uint8_t reserved;
  MaskEntry masks[MASKS_PER_PC];
};

// flags: bit 0 valid, bit 1 filled in L1, bit 2 already demanded.
struct RequestEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner;
  uint8_t candidate;
  uint8_t flags;
};

PcEntry pc_table[PC_ENTRIES];
RequestEntry requests[REQUEST_ENTRIES];
uint64_t resident_lines[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint32_t load_clock;

uint32_t mix32(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int pc_index(uint64_t ip) {
  return static_cast<int>(mix32(ip) & (PC_ENTRIES - 1));
}

int request_base(uint64_t line) {
  uint64_t x = line * 11400714819323198485ULL;
  return static_cast<int>((x >> 54) & (REQUEST_ENTRIES - 2));
}

bool expired(const RequestEntry& r) {
  return static_cast<uint32_t>(load_clock - r.stamp) > REQUEST_LIFETIME;
}

int find_request(uint64_t line) {
  const int base = request_base(line);
  for (int w = 0; w < 2; ++w) {
    RequestEntry& r = requests[base + w];
    if ((r.flags & 1U) && expired(r)) r.flags = 0;
    if ((r.flags & 1U) && r.line == line) return base + w;
  }
  return -1;
}

bool line_is_requested(uint64_t line) {
  const int i = find_request(line);
  return i >= 0 && (requests[i].flags & 4U) == 0;
}

void remember_request(uint64_t line, int owner, int candidate) {
  const int base = request_base(line);
  int victim = base;
  for (int w = 0; w < 2; ++w) {
    const int i = base + w;
    RequestEntry& r = requests[i];
    if ((r.flags & 1U) && expired(r)) r.flags = 0;
    if ((r.flags & 1U) && r.line == line) {
      victim = i;
      break;
    }
    if (!(r.flags & 1U)) {
      victim = i;
      break;
    }
    if (static_cast<uint32_t>(load_clock - r.stamp) >
        static_cast<uint32_t>(load_clock - requests[victim].stamp))
      victim = i;
  }
  RequestEntry& r = requests[victim];
  r.line = line;
  r.stamp = load_clock;
  r.owner = static_cast<uint16_t>(owner);
  r.candidate = static_cast<uint8_t>(candidate);
  r.flags = 1U;
}

void clear_requests_for_owner(int owner) {
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    if ((requests[i].flags & 1U) && requests[i].owner == owner)
      requests[i].flags = 0;
  }
}

bool line_is_resident(uint64_t line) {
  const int set = static_cast<int>(line & 63U);
  const int base = set * WAYS;
  for (int way = 0; way < WAYS; ++way) {
    const int i = base + way;
    if (resident_valid[i] && resident_lines[i] == line) return true;
  }
  return false;
}

void adjust_utility(int owner, int candidate, int delta) {
  if (owner < 0 || owner >= PC_ENTRIES || candidate < 0 || candidate >= MASKS_PER_PC)
    return;
  MaskEntry& m = pc_table[owner].masks[candidate];
  if (!pc_table[owner].valid || !m.valid) return;
  int value = static_cast<int>(m.utility) + delta;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  m.utility = static_cast<uint8_t>(value);
}

void train_mask(PcEntry& p, uint64_t mask) {
  int chosen = -1;
  for (int i = 0; i < MASKS_PER_PC; ++i) {
    if (p.masks[i].valid && p.masks[i].mask == mask) {
      chosen = i;
      break;
    }
  }
  if (chosen >= 0) {
    MaskEntry& m = p.masks[chosen];
    if (m.support < 15) ++m.support;
    if (m.bad) --m.bad;
    return;
  }

  int victim = -1;
  for (int i = 0; i < MASKS_PER_PC; ++i) {
    if (!p.masks[i].valid) {
      victim = i;
      break;
    }
    if (victim < 0 || p.masks[i].support + p.masks[i].good - p.masks[i].bad <
                           p.masks[victim].support + p.masks[victim].good - p.masks[victim].bad)
      victim = i;
  }
  MaskEntry& m = p.masks[victim];
  if (!m.valid || m.support <= 1 || m.bad > m.good + 2) {
    m.mask = mask;
    m.support = 1;
    m.good = 0;
    m.bad = 0;
    m.utility = 8;
    m.valid = 1;
  } else {
    if (m.support) --m.support;
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(requests, 0, sizeof(requests));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;
  ++load_clock;

  const int index = pc_index(ip);
  PcEntry& p = pc_table[index];
  if (!p.valid || p.tag != ip) {
    if (p.valid) clear_requests_for_owner(index);
    memset(&p, 0, sizeof(p));
    p.valid = 1;
    p.tag = ip;
  }

  // A demand can validate an outstanding prediction, and useful-prefetch
  // feedback is attributed to the PC class and mask that issued it.
  const int demand_request = find_request(line);
  if (demand_request >= 0) {
    RequestEntry& r = requests[demand_request];
    if (r.owner == index && r.candidate < MASKS_PER_PC && p.masks[r.candidate].valid) {
      MaskEntry& m = p.masks[r.candidate];
      if (m.good < 15) ++m.good;
      if (useful_prefetch) {
        adjust_utility(index, r.candidate, 2);
      } else if (r.flags & 2U) {
        adjust_utility(index, r.candidate, -1);
        if (m.bad < 15) ++m.bad;
      }
    }
    r.flags = static_cast<uint8_t>(r.flags | 4U);
    r.stamp = load_clock;
  }

  if (p.have_last && p.last_line != line)
    train_mask(p, p.last_line ^ line);

  // Rank learned transforms using observed repetition and subsequent demand
  // validation. Utility remains local to this PC/mask pair.
  int best = -1;
  int best_score = -100000;
  for (int i = 0; i < MASKS_PER_PC; ++i) {
    const MaskEntry& m = p.masks[i];
    if (!m.valid || m.support < XOR_MIN_SUPPORT) continue;
    const int score = 2 * static_cast<int>(m.support) +
                      2 * static_cast<int>(m.good) - 2 * static_cast<int>(m.bad);
    if (score > best_score) {
      best_score = score;
      best = i;
    }
  }

  if (best >= 0) {
    MaskEntry& m = p.masks[best];
    ++p.issue_clock;
    // Even a poor local record can probe occasionally at L2; stronger
    // records can use L1, while weak ones avoid polluting the L1D.
    const bool sparse_probe = (m.utility == 0 && (p.issue_clock & 7U) != 0);
    if (!sparse_probe) {
      const uint64_t target = line ^ m.mask;
      if (target != line && !line_is_resident(target) && !line_is_requested(target)) {
        const int fill_l1 = (m.utility >= 7 && m.bad <= m.good + 1) ? 1 : 0;
        if (prefetch_line(target << 6, fill_l1) != 0)
          remember_request(target, index, best);
      }
    }
  }

  p.last_line = line;
  p.have_last = 1;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int req = find_request(evicted_line);
    if (req >= 0) {
      RequestEntry& r = requests[req];
      if ((r.flags & 2U) && !(r.flags & 4U)) {
        adjust_utility(r.owner, r.candidate, -2);
        if (r.owner < PC_ENTRIES && r.candidate < MASKS_PER_PC &&
            pc_table[r.owner].valid && pc_table[r.owner].masks[r.candidate].valid &&
            pc_table[r.owner].masks[r.candidate].bad < 15)
          ++pc_table[r.owner].masks[r.candidate].bad;
      }
      r.flags = 0;
    }
  }

  if (set >= 0 && set < SETS && way >= 0 && way < WAYS) {
    const int i = set * WAYS + way;
    resident_lines[i] = line;
    resident_valid[i] = 1;
  }

  if (prefetch) {
    const int req = find_request(line);
    if (req >= 0) {
      requests[req].flags = static_cast<uint8_t>(requests[req].flags | 2U);
      requests[req].stamp = load_clock;
    }
  }
}