#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 128;
constexpr int CLASS_COUNT = 64;
constexpr int CATALOG_SIZE = 8;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int SHADOW_DEPTH = 12;
constexpr int REQUESTS = 2048;
constexpr int VICTIMS = 512;
static const int UNCERTAIN_L1_TRIALS = 4;

struct OffsetEntry {
  uint8_t offset;
  uint8_t count;
};
struct PcEntry {
  uint64_t tag;
  bool valid;
  OffsetEntry offsets[CATALOG_SIZE];
};
struct Outcome {
  uint8_t issued;
  uint8_t useful;
  uint8_t waste;
  uint8_t returned;
};
struct ShadowLine {
  uint64_t line;
  bool valid;
};
struct Request {
  uint64_t line;
  uint32_t age;
  uint8_t cls;
  uint8_t set;
  uint8_t state; // 1: accepted L1 request, 2: L1 fill, 3: accepted L2-only request
};
struct Victim {
  uint64_t line;
  uint8_t cls;
  uint8_t set;
  bool valid;
};

PcEntry pc_table[PC_ENTRIES];
Outcome outcomes[CLASS_COUNT][SETS];
ShadowLine shadow[SETS][SHADOW_DEPTH];
Request requests[REQUESTS];
Victim victims[VICTIMS];
uint64_t resident[SETS * WAYS];
uint32_t load_clock;
uint32_t decay_clock;

inline uint32_t mix32(uint64_t x) {
  x ^= x >> 17;
  x ^= x >> 31;
  x *= 0x9e3779b97f4a7c15ULL;
  x ^= x >> 29;
  return static_cast<uint32_t>(x);
}
inline uint32_t request_hash(uint64_t line) {
  return mix32(line) & (REQUESTS - 1);
}
inline uint32_t victim_hash(uint64_t line) {
  return mix32(line ^ 0x6a09e667f3bcc909ULL) & (VICTIMS - 1);
}
inline uint8_t load_class(uint64_t ip) {
  return static_cast<uint8_t>(mix32(ip) & (CLASS_COUNT - 1));
}
inline void sat_inc(uint8_t &v) {
  if (v != 255) ++v;
}

int find_request(uint64_t line) {
  Request &r = requests[request_hash(line)];
  if (r.state == 0 || r.line != line) return -1;
  if (static_cast<uint32_t>(load_clock - r.age) > 256) {
    r.state = 0;
    return -1;
  }
  return static_cast<int>(request_hash(line));
}

bool resident_line(uint64_t line) {
  const int set = static_cast<int>(line & (SETS - 1));
  const uint64_t encoded = line + 1;
  const int base = set * WAYS;
  for (int w = 0; w < WAYS; ++w)
    if (resident[base + w] == encoded) return true;
  return false;
}

bool shadow_contains(uint64_t line, int set) {
  for (int i = 0; i < SHADOW_DEPTH; ++i)
    if (shadow[set][i].valid && shadow[set][i].line == line) return true;
  return false;
}

void expire_victim(uint64_t line, int set) {
  Victim &v = victims[victim_hash(line)];
  if (v.valid && v.line == line && v.set == set) v.valid = false;
}

void shadow_touch(uint64_t line, int set) {
  int found = -1;
  for (int i = 0; i < SHADOW_DEPTH; ++i) {
    if (shadow[set][i].valid && shadow[set][i].line == line) {
      found = i;
      break;
    }
  }
  if (found < 0) {
    if (shadow[set][SHADOW_DEPTH - 1].valid)
      expire_victim(shadow[set][SHADOW_DEPTH - 1].line, set);
    found = SHADOW_DEPTH - 1;
  }
  for (int i = found; i > 0; --i) shadow[set][i] = shadow[set][i - 1];
  shadow[set][0].line = line;
  shadow[set][0].valid = true;
}

void note_victim_return(uint64_t line) {
  Victim &v = victims[victim_hash(line)];
  if (v.valid && v.line == line) {
    sat_inc(outcomes[v.cls][v.set].returned);
    v.valid = false;
  }
}

void note_useful(uint64_t line) {
  const int ri = find_request(line);
  if (ri < 0) return;
  Request &r = requests[ri];
  if (r.state == 2) {
    sat_inc(outcomes[r.cls][r.set].useful);
    r.state = 0;
  }
}

void decay_outcomes() {
  for (int c = 0; c < CLASS_COUNT; ++c) {
    for (int s = 0; s < SETS; ++s) {
      Outcome &o = outcomes[c][s];
      o.issued >>= 1;
      o.useful >>= 1;
      o.waste >>= 1;
      o.returned >>= 1;
    }
  }
}

int observe_offset(PcEntry &p, uint8_t offset) {
  int match = -1;
  int empty = -1;
  int weakest = 0;
  for (int i = 0; i < CATALOG_SIZE; ++i) {
    OffsetEntry &e = p.offsets[i];
    if (e.count && e.offset == offset) {
      match = i;
      break;
    }
    if (e.count == 0) empty = i;
    else if (p.offsets[weakest].count == 0 || e.count < p.offsets[weakest].count)
      weakest = i;
  }
  if (match >= 0) {
    sat_inc(p.offsets[match].count);
    return match;
  }
  const int slot = (empty >= 0) ? empty : weakest;
  p.offsets[slot].offset = offset;
  p.offsets[slot].count = 1;
  return slot;
}

static const int MIN_USEFUL_RATE = 5;
static const int VICTIM_RISK_WEIGHT = 6;

bool choose_l1(const Outcome &o) {
  if (o.issued < UNCERTAIN_L1_TRIALS) return true;
  const int issued = static_cast<int>(o.issued);
  const int useful = static_cast<int>(o.useful);
  const int harm = VICTIM_RISK_WEIGHT * static_cast<int>(o.returned) +
                   3 * static_cast<int>(o.waste);
  // Require evidence of useful L1 arrivals as well as a favorable victim-risk balance.
  return MIN_USEFUL_RATE * useful >= issued &&
         4 * useful + issued >= harm;
}

bool choose_l2(const Outcome &o) {
  const int useful = static_cast<int>(o.useful);
  const int harm = 4 * static_cast<int>(o.returned) +
                   3 * static_cast<int>(o.waste);
  return useful != 0 && 3 * useful > harm;
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(outcomes, 0, sizeof(outcomes));
  memset(shadow, 0, sizeof(shadow));
  memset(requests, 0, sizeof(requests));
  memset(victims, 0, sizeof(victims));
  memset(resident, 0, sizeof(resident));
  load_clock = 0;
  decay_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++load_clock;
  if (++decay_clock >= 1024) {
    decay_clock = 0;
    decay_outcomes();
  }

  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & (SETS - 1));
  if (useful_prefetch) note_useful(line);
  note_victim_return(line);
  shadow_touch(line, set);

  const uint32_t pidx = mix32(ip) & (PC_ENTRIES - 1);
  PcEntry &p = pc_table[pidx];
  if (!p.valid || p.tag != ip) {
    memset(&p, 0, sizeof(p));
    p.valid = true;
    p.tag = ip;
  }
  const uint8_t offset = static_cast<uint8_t>(line & 63);
  observe_offset(p, offset);

  const uint8_t cls = load_class(ip);
  int best = -1;
  int best_score = -100000;
  for (int i = 0; i < CATALOG_SIZE; ++i) {
    const OffsetEntry &e = p.offsets[i];
    if (e.count < 2 || e.offset == offset) continue;
    const uint64_t target = (line & ~uint64_t(63)) + e.offset;
    if (resident_line(target) || find_request(target) >= 0) continue;

    const uint8_t target_set = static_cast<uint8_t>(target & (SETS - 1));
    const Outcome &o = outcomes[cls][target_set];
    const int issued = static_cast<int>(o.issued);
    const int useful = static_cast<int>(o.useful);
    const int victim_harm = static_cast<int>(o.returned) +
                            2 * static_cast<int>(o.waste);
    int score = 8 * static_cast<int>(e.count);
    if (issued < UNCERTAIN_L1_TRIALS) score += 8;
    else score += (12 * useful - 8 * victim_harm) / (issued + 1);
    if (score > best_score) {
      best_score = score;
      best = i;
    }
  }
  if (best < 0) return;

  const uint64_t target = (line & ~uint64_t(63)) + p.offsets[best].offset;
  const uint8_t target_set = static_cast<uint8_t>(target & (SETS - 1));
  Outcome &o = outcomes[cls][target_set];
  const bool to_l1 = choose_l1(o);
  const bool to_l2 = !to_l1 && choose_l2(o);
  if (!to_l1 && !to_l2) return;

  if (prefetch_line(target << 6, to_l1 ? 1 : 0) == 0) return;
  Request &r = requests[request_hash(target)];
  r.line = target;
  r.age = load_clock;
  r.cls = cls;
  r.set = target_set;
  r.state = to_l1 ? 1 : 3;
  if (to_l1) sat_inc(o.issued);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set >= 0 && set < SETS && way >= 0 && way < WAYS) {
    const int slot = set * WAYS + way;
    if (evicted_addr != 0) {
      const uint64_t old_line = evicted_addr >> 6;
      if (resident[slot] == old_line + 1 || resident[slot] == 0)
        resident[slot] = 0;
    }
    resident[slot] = line + 1;
  }

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int ri = find_request(old_line);
    if (ri >= 0 && requests[ri].state == 2) {
      Request &old = requests[ri];
      sat_inc(outcomes[old.cls][old.set].waste);
      old.state = 0;
    }
  }

  if (prefetch) {
    const int ri = find_request(line);
    if (ri >= 0 && requests[ri].state == 1) requests[ri].state = 2;

    if (evicted_addr != 0) {
      const uint64_t victim_line = evicted_addr >> 6;
      const int victim_set = (set >= 0 && set < SETS) ? set : static_cast<int>(victim_line & (SETS - 1));
      if (shadow_contains(victim_line, victim_set)) {
        const int use_ri = find_request(line);
        if (use_ri >= 0) {
          Request &origin = requests[use_ri];
          Victim &v = victims[victim_hash(victim_line)];
          v.line = victim_line;
          v.cls = origin.cls;
          v.set = origin.set;
          v.valid = true;
        }
      }
    }
  } else {
    shadow_touch(line, static_cast<int>(line & (SETS - 1)));
  }
}