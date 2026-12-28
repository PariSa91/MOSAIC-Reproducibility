#include "pf_api.h"

namespace {

static const int PC_ENTRIES = 512;
static const int HYPOTHESES = 4;
static const int REQUEST_ENTRIES = 512;
static const int RESIDENT_ENTRIES = 2048;
static const int MIN_MASK_SUPPORT = 3;
static const uint64_t REQUEST_TTL = 2048;

struct Hypothesis {
  uint64_t mask;
  uint64_t next_mask;
  uint8_t support;
  uint8_t next_support;
  uint8_t useful;
  uint8_t wasted;
  bool valid;
};

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  uint64_t last_mask;
  Hypothesis hypotheses[HYPOTHESES];
  bool has_last_mask;
  bool valid;
};

struct RequestEntry {
  uint64_t line;
  uint64_t age;
  uint64_t pc_tag;
  uint64_t mask;
  uint16_t pc_index;
  uint8_t hypothesis_index;
  bool valid;
  bool filled_l1;
};

struct ResidentEntry {
  uint64_t line;
  bool valid;
};

PcEntry pc_table[PC_ENTRIES];
RequestEntry request_table[REQUEST_ENTRIES];
ResidentEntry resident_table[RESIDENT_ENTRIES];
uint64_t tick;

uint64_t mix_line(uint64_t line) {
  line ^= line >> 23;
  line *= 0x2127599bf4325c37ULL;
  line ^= line >> 47;
  return line;
}

int resident_slot(uint64_t line) {
  return static_cast<int>(mix_line(line) % RESIDENT_ENTRIES);
}

bool is_resident(uint64_t line) {
  const ResidentEntry &e = resident_table[resident_slot(line)];
  return e.valid && e.line == line;
}

void mark_resident(uint64_t line) {
  ResidentEntry &e = resident_table[resident_slot(line)];
  e.line = line;
  e.valid = true;
}

void clear_resident(uint64_t line) {
  ResidentEntry &e = resident_table[resident_slot(line)];
  if (e.valid && e.line == line) e.valid = false;
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    RequestEntry &r = request_table[i];
    if (r.valid && tick - r.age > REQUEST_TTL) r.valid = false;
    if (r.valid && r.line == line) return i;
  }
  return -1;
}

int allocate_request() {
  int victim = -1;
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    if (!request_table[i].valid) return i;
    if (victim < 0 || request_table[i].age < request_table[victim].age)
      victim = i;
  }
  return victim;
}

int find_hypothesis(const PcEntry &pc, uint64_t mask) {
  for (int i = 0; i < HYPOTHESES; ++i)
    if (pc.hypotheses[i].valid && pc.hypotheses[i].mask == mask) return i;
  return -1;
}

void saturating_increment(uint8_t &value) {
  if (value < 31) ++value;
}

void update_feedback(const RequestEntry &r, bool useful) {
  if (r.pc_index >= PC_ENTRIES || r.hypothesis_index >= HYPOTHESES) return;
  PcEntry &pc = pc_table[r.pc_index];
  if (!pc.valid || pc.tag != r.pc_tag) return;
  Hypothesis &h = pc.hypotheses[r.hypothesis_index];
  if (!h.valid || h.mask != r.mask) return;
  if (useful) saturating_increment(h.useful);
  else saturating_increment(h.wasted);
}

void train_mask(PcEntry &pc, uint64_t mask, uint64_t next_mask) {
  if (mask == 0 || next_mask == 0) return;
  int index = find_hypothesis(pc, mask);
  if (index >= 0) {
    Hypothesis &h = pc.hypotheses[index];
    saturating_increment(h.support);
    if (h.next_mask == next_mask) {
      saturating_increment(h.next_support);
    } else if (h.next_support <= 1) {
      h.next_mask = next_mask;
      h.next_support = 1;
    } else {
      --h.next_support;
    }
    return;
  }

  int victim = -1;
  for (int i = 0; i < HYPOTHESES; ++i) {
    if (!pc.hypotheses[i].valid) {
      victim = i;
      break;
    }
    if (victim < 0 || pc.hypotheses[i].support < pc.hypotheses[victim].support)
      victim = i;
  }

  Hypothesis &h = pc.hypotheses[victim];
  if (h.valid && h.support > 1) return;
  memset(&h, 0, sizeof(h));
  h.mask = mask;
  h.next_mask = next_mask;
  h.support = 1;
  h.next_support = 1;
  h.valid = true;
}

int hypothesis_score(const Hypothesis &h) {
  return 2 * static_cast<int>(h.support) + 3 * static_cast<int>(h.useful)
       - 4 * static_cast<int>(h.wasted);
}

void consider_prefetch(PcEntry &pc, int pc_index, uint64_t line) {
  int best = -1;
  int best_score = -1000000;
  uint64_t target = 0;

  for (int i = 0; i < HYPOTHESES; ++i) {
    const Hypothesis &h = pc.hypotheses[i];
    if (!h.valid || h.next_support < MIN_MASK_SUPPORT) continue;
    if (h.wasted >= 2 && h.wasted > h.useful) continue;

    // Apply the observed successor relation, not the current mask as a replay.
    uint64_t candidate = line ^ h.next_mask;
    if (candidate == line || is_resident(candidate) || find_request(candidate) >= 0)
      continue;

    int score = hypothesis_score(h) + 2 * static_cast<int>(h.next_support);
    if (score > best_score) {
      best_score = score;
      best = i;
      target = candidate;
    }
  }
  if (best < 0) return;

  Hypothesis &h = pc.hypotheses[best];
  bool fill_l1 = (h.useful + h.wasted >= 3 &&
                  static_cast<int>(h.useful) >= static_cast<int>(h.wasted) + 2);
  if (h.wasted >= 2 && h.wasted > h.useful) return;
  if (!prefetch_line(target << 6, fill_l1 ? 1 : 0)) return;

  int slot = allocate_request();
  RequestEntry &r = request_table[slot];
  r.line = target;
  r.age = tick;
  r.pc_tag = pc.tag;
  r.mask = h.mask;
  r.pc_index = static_cast<uint16_t>(pc_index);
  r.hypothesis_index = static_cast<uint8_t>(best);
  r.valid = true;
  r.filled_l1 = false;
}

} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(request_table, 0, sizeof(request_table));
  memset(resident_table, 0, sizeof(resident_table));
  tick = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++tick;
  uint64_t line = addr >> 6;

  int pc_index = static_cast<int>(ip % PC_ENTRIES);
  PcEntry &pc = pc_table[pc_index];
  if (!pc.valid || pc.tag != ip) {
    memset(&pc, 0, sizeof(pc));
    pc.tag = ip;
    pc.last_line = line;
    pc.valid = true;
  } else {
    uint64_t observed_mask = pc.last_line ^ line;
    if (observed_mask != 0) {
      if (pc.has_last_mask) train_mask(pc, pc.last_mask, observed_mask);
      pc.last_mask = observed_mask;
      pc.has_last_mask = true;
    }
    pc.last_line = line;
  }

  int request_index = find_request(line);
  if (request_index >= 0) {
    RequestEntry &r = request_table[request_index];
    // An L2-only prefetch can still avoid a memory access when demanded.
    update_feedback(r, useful_prefetch != 0 || !r.filled_l1);
    r.valid = false;
  }
  if (cache_hit) mark_resident(line);

  consider_prefetch(pc, pc_index, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    uint64_t old_line = evicted_addr >> 6;
    clear_resident(old_line);
    int old_request = find_request(old_line);
    if (old_request >= 0) {
      RequestEntry &r = request_table[old_request];
      if (r.filled_l1) update_feedback(r, false);
      r.valid = false;
    }
  }

  mark_resident(line);
  if (prefetch) {
    int request_index = find_request(line);
    if (request_index >= 0) request_table[request_index].filled_l1 = true;
  }
}