#include "pf_api.h"

namespace {
#define MAX_CANDIDATE_AGE 4096

constexpr unsigned LINE_ENTRIES = 512;
constexpr unsigned PC_ENTRIES = 128;
constexpr unsigned TARGETS_PER_PC = 3;
constexpr unsigned PENDING_ENTRIES = 128;
constexpr uint8_t F_VALID = 1u;
constexpr uint8_t F_RESIDENT = 2u;
constexpr uint8_t F_STORE_ORIGIN = 4u;
constexpr uint8_t F_CANDIDATE = 8u;
constexpr uint8_t F_PREFETCHED = 16u;
constexpr uint8_t F_INFLIGHT = 32u;

struct LineState {
  uint64_t line;
  uint32_t candidate_tick;
  uint32_t request_tick;
  uint16_t owner_pc;
  uint8_t owner_target;
  uint8_t flags;
};

struct TargetState {
  uint64_t line;
  uint32_t last_issue;
  uint8_t support;
  uint8_t useful;
  uint8_t unused;
  uint8_t valid;
};

struct PcState {
  uint64_t tag;
  uint8_t valid;
  TargetState targets[TARGETS_PER_PC];
};

struct PendingLoad {
  uint64_t line;
  uint64_t ip;
  uint32_t tick;
  uint8_t valid;
};

LineState line_table[LINE_ENTRIES];
PcState pc_table[PC_ENTRIES];
PendingLoad pending_table[PENDING_ENTRIES];
uint32_t load_clock;

LineState* find_line(uint64_t line, bool create) {
  LineState& s = line_table[line & (LINE_ENTRIES - 1)];
  if ((s.flags & F_VALID) && s.line == line) return &s;
  if (!create) return nullptr;
  memset(&s, 0, sizeof(s));
  s.line = line;
  s.flags = F_VALID;
  return &s;
}

PcState* find_pc(uint64_t ip, bool create) {
  PcState& p = pc_table[(ip ^ (ip >> 11) ^ (ip >> 23)) & (PC_ENTRIES - 1)];
  if (p.valid && p.tag == ip) return &p;
  if (!create) return nullptr;
  memset(&p, 0, sizeof(p));
  p.tag = ip;
  p.valid = 1;
  return &p;
}

bool has_pending_load(uint64_t line) {
  PendingLoad& p = pending_table[line & (PENDING_ENTRIES - 1)];
  if (!p.valid || p.line != line) return false;
  if (static_cast<uint32_t>(load_clock - p.tick) > 4096u) {
    p.valid = 0;
    return false;
  }
  p.valid = 0;
  return true;
}

void remember_pending_load(uint64_t line, uint64_t ip) {
  PendingLoad& p = pending_table[line & (PENDING_ENTRIES - 1)];
  p.line = line;
  p.ip = ip;
  p.tick = load_clock;
  p.valid = 1;
}

void penalize_owner(const LineState& s) {
  if (s.owner_pc >= PC_ENTRIES || s.owner_target >= TARGETS_PER_PC) return;
  PcState& p = pc_table[s.owner_pc];
  if (!p.valid) return;
  TargetState& t = p.targets[s.owner_target];
  if (t.valid && t.line == s.line && t.unused < 15) ++t.unused;
}

int associate_target(uint64_t ip, uint64_t line) {
  PcState* p = find_pc(ip, true);
  int chosen = -1;
  for (unsigned i = 0; i < TARGETS_PER_PC; ++i) {
    TargetState& t = p->targets[i];
    if (t.valid && t.line == line) {
      chosen = static_cast<int>(i);
      break;
    }
    if (!t.valid && chosen < 0) chosen = static_cast<int>(i);
  }
  if (chosen < 0) {
    unsigned weakest = 0;
    int weakest_score = 100000;
    for (unsigned i = 0; i < TARGETS_PER_PC; ++i) {
      const TargetState& t = p->targets[i];
      const int score = 2 * static_cast<int>(t.useful) + static_cast<int>(t.support) -
                        3 * static_cast<int>(t.unused);
      if (score < weakest_score) {
        weakest_score = score;
        weakest = i;
      }
    }
    chosen = static_cast<int>(weakest);
  }
  TargetState& t = p->targets[chosen];
  if (!t.valid || t.line != line) {
    memset(&t, 0, sizeof(t));
    t.line = line;
    t.valid = 1;
  }
  if (t.support < 15) ++t.support;
  return chosen;
}

void reward_useful(LineState* s) {
  if (!s || !(s->flags & F_PREFETCHED)) return;
  if (s->owner_pc < PC_ENTRIES && s->owner_target < TARGETS_PER_PC) {
    PcState& p = pc_table[s->owner_pc];
    if (p.valid) {
      TargetState& t = p.targets[s->owner_target];
      if (t.valid && t.line == s->line && t.useful < 15) ++t.useful;
    }
  }
  s->flags &= static_cast<uint8_t>(~F_PREFETCHED);
}
}

void pf_init() {
  memset(line_table, 0, sizeof(line_table));
  memset(pc_table, 0, sizeof(pc_table));
  memset(pending_table, 0, sizeof(pending_table));
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;
  LineState* current = find_line(line, false);
  if (useful_prefetch) reward_useful(current);

  if (!cache_hit) {
    if (current) {
      current->flags &= static_cast<uint8_t>(~F_INFLIGHT);
      if ((current->flags & F_CANDIDATE) && !(current->flags & F_RESIDENT) &&
          static_cast<uint32_t>(load_clock - current->candidate_tick) <= MAX_CANDIDATE_AGE) {
        associate_target(ip, line);
      }
    }
    remember_pending_load(line, ip);
  }

  PcState* p = find_pc(ip, false);
  if (!p) return;

  // Probe this load PC's compact handoff list on every load. Only a live,
  // recently evicted store-origin line is eligible to issue.
  for (unsigned i = 0; i < TARGETS_PER_PC; ++i) {
    TargetState& t = p->targets[i];
    if (!t.valid) continue;
    LineState* target = find_line(t.line, false);
    if (!target || !(target->flags & F_CANDIDATE) || (target->flags & F_RESIDENT)) continue;
    if (static_cast<uint32_t>(load_clock - target->candidate_tick) > MAX_CANDIDATE_AGE) continue;
    if (target->flags & F_INFLIGHT) {
      if (static_cast<uint32_t>(load_clock - target->request_tick) < 256u) continue;
      target->flags &= static_cast<uint8_t>(~F_INFLIGHT);
    }

    const uint32_t cooldown = (t.useful > t.unused) ? 4u : 32u;
    if (t.last_issue && static_cast<uint32_t>(load_clock - t.last_issue) < cooldown) continue;

    // Proven handoffs may occupy L1; uncertain ones use L2 to limit pollution.
    const int fill_l1 = (t.useful > t.unused && t.useful != 0) ? 1 : 0;
    if (prefetch_line(t.line << 6, fill_l1) != 0) {
      target->flags |= F_INFLIGHT;
      target->request_tick = load_clock;
      target->owner_pc = static_cast<uint16_t>(p - pc_table);
      target->owner_target = static_cast<uint8_t>(i);
      t.last_issue = load_clock;
      break;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    LineState* old = find_line(old_line, false);
    if (old) {
      if (old->flags & F_PREFETCHED) penalize_owner(*old);
      old->flags &= static_cast<uint8_t>(~(F_RESIDENT | F_PREFETCHED | F_INFLIGHT));
      if (old->flags & F_STORE_ORIGIN) {
        old->flags |= F_CANDIDATE;
        old->candidate_tick = load_clock;
      } else {
        old->flags &= static_cast<uint8_t>(~F_CANDIDATE);
      }
    }
  }

  const bool matched_load = !prefetch && has_pending_load(line);
  LineState* s = find_line(line, true);
  const uint8_t prior = s->flags;
  s->flags |= F_RESIDENT;
  s->flags &= static_cast<uint8_t>(~F_INFLIGHT);
  if (prefetch) {
    s->flags |= F_PREFETCHED;
    // Preserve store-origin evidence across a speculative residency.
    if (!(prior & F_STORE_ORIGIN)) s->flags &= static_cast<uint8_t>(~F_CANDIDATE);
  } else if (matched_load) {
    s->flags &= static_cast<uint8_t>(~(F_STORE_ORIGIN | F_CANDIDATE | F_PREFETCHED));
  } else {
    // A non-prefetch fill without a matching load miss is a possible store fill.
    s->flags |= F_STORE_ORIGIN;
    s->flags &= static_cast<uint8_t>(~(F_CANDIDATE | F_PREFETCHED));
  }
  if (prefetch) s->owner_pc = s->owner_pc;
  else {
    s->owner_pc = 0;
    s->owner_target = 0;
  }
}