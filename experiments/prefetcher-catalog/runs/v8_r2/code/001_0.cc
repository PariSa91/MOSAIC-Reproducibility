#include "pf_api.h"

namespace {
static const int CONTEXTS = 2048;
static const int CANDIDATES = 3;
static const int REVERSE_ENTRIES = 4096;
static const int TRACK_ENTRIES = 2048;
static const int EVIDENCE_THRESHOLD = 1;
static const int L1_TRIAL_EVIDENCE = 2;
static const uint64_t REQUEST_COOLDOWN = 48;

struct Candidate {
  uint64_t victim;
  uint64_t last_request;
  uint8_t evidence;
  uint8_t l1_useful;
  uint8_t l1_unused;
  bool valid;
};
struct Context {
  uint64_t incoming;
  Candidate candidate[CANDIDATES];
  bool valid;
};
struct ReverseEntry {
  uint64_t victim;
  uint64_t incoming;
  uint8_t slot;
  bool valid;
};
struct TrackedPrefetch {
  uint64_t line;
  uint64_t incoming;
  uint64_t victim;
  bool valid;
};

Context contexts[CONTEXTS];
ReverseEntry reverse_table[REVERSE_ENTRIES];
TrackedPrefetch tracked[TRACK_ENTRIES];
uint64_t load_clock;

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}
inline unsigned context_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line) % CONTEXTS);
}
inline unsigned reverse_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line ^ 0x9e3779b97f4a7c15ULL) % REVERSE_ENTRIES);
}
inline unsigned track_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line ^ 0xd1b54a32d192ed03ULL) % TRACK_ENTRIES);
}

Context *get_context(uint64_t incoming, bool create) {
  Context &c = contexts[context_index(incoming)];
  if (c.valid && c.incoming == incoming)
    return &c;
  if (!create)
    return nullptr;
  c = Context{};
  c.incoming = incoming;
  c.valid = true;
  return &c;
}

Candidate *find_candidate(uint64_t incoming, uint64_t victim) {
  Context *c = get_context(incoming, false);
  if (!c)
    return nullptr;
  for (int i = 0; i < CANDIDATES; ++i)
    if (c->candidate[i].valid && c->candidate[i].victim == victim)
      return &c->candidate[i];
  return nullptr;
}

void record_pair(uint64_t incoming, uint64_t victim) {
  if (incoming == victim)
    return;
  Context *c = get_context(incoming, true);
  int chosen = -1;
  for (int i = 0; i < CANDIDATES; ++i) {
    if (c->candidate[i].valid && c->candidate[i].victim == victim) {
      chosen = i;
      break;
    }
    if (!c->candidate[i].valid && chosen < 0)
      chosen = i;
  }
  if (chosen < 0) {
    chosen = 0;
    for (int i = 1; i < CANDIDATES; ++i) {
      const Candidate &a = c->candidate[i];
      const Candidate &b = c->candidate[chosen];
      if (a.evidence < b.evidence ||
          (a.evidence == b.evidence && a.last_request < b.last_request))
        chosen = i;
    }
  }
  Candidate &d = c->candidate[chosen];
  if (!d.valid || d.victim != victim) {
    d = Candidate{};
    d.victim = victim;
    d.valid = true;
  }
  ReverseEntry &r = reverse_table[reverse_index(victim)];
  r.victim = victim;
  r.incoming = incoming;
  r.slot = static_cast<uint8_t>(chosen);
  r.valid = true;
}

void credit_refault(uint64_t victim) {
  ReverseEntry &r = reverse_table[reverse_index(victim)];
  if (!r.valid || r.victim != victim)
    return;
  Candidate *d = find_candidate(r.incoming, victim);
  if (d && d->evidence < 7)
    ++d->evidence;
}

void feedback(uint64_t line, bool useful) {
  TrackedPrefetch &t = tracked[track_index(line)];
  if (!t.valid || t.line != line)
    return;
  Candidate *d = find_candidate(t.incoming, t.victim);
  if (d) {
    uint8_t &value = useful ? d->l1_useful : d->l1_unused;
    if (value < 7)
      ++value;
    if (!useful && d->evidence > 0)
      --d->evidence;
  }
  t.valid = false;
}
} // namespace

void pf_init() {
  memset(contexts, 0, sizeof(contexts));
  memset(reverse_table, 0, sizeof(reverse_table));
  memset(tracked, 0, sizeof(tracked));
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;

  if (useful_prefetch)
    feedback(line, true);
  if (!cache_hit)
    credit_refault(line);

  Context *c = get_context(line, false);
  if (!c)
    return;

  Candidate *best = nullptr;
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &d = c->candidate[i];
    if (!d.valid || d.evidence < EVIDENCE_THRESHOLD)
      continue;
    if (!best || d.evidence > best->evidence ||
        (d.evidence == best->evidence && d.l1_useful > best->l1_useful))
      best = &d;
  }
  if (!best || load_clock - best->last_request < REQUEST_COOLDOWN)
    return;

  // L2 is the conservative default. After repeated observed refaults, permit
  // a limited L1 probe; subsequent L1 placement requires positive use feedback.
  const bool l1_feedback_positive = best->l1_useful > best->l1_unused;
  const bool l1_probe = best->l1_useful == 0 && best->l1_unused == 0 &&
                        best->evidence >= L1_TRIAL_EVIDENCE;
  const int fill_l1 = (l1_feedback_positive || l1_probe) ? 1 : 0;
  if (prefetch_line(best->victim << 6, fill_l1)) {
    best->last_request = load_clock;
    if (fill_l1) {
      TrackedPrefetch &t = tracked[track_index(best->victim)];
      t.line = best->victim;
      t.incoming = line;
      t.victim = best->victim;
      t.valid = true;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t incoming = addr >> 6;
  if (evicted_addr != 0) {
    const uint64_t evicted = evicted_addr >> 6;
    feedback(evicted, false);
    record_pair(incoming, evicted);
  }
  if (prefetch) {
    TrackedPrefetch &t = tracked[track_index(incoming)];
    // Preserve ownership for a matching request; otherwise mark this prefetched
    // fill as unowned so an eviction cannot penalize an unrelated association.
    if (!t.valid || t.line != incoming) {
      t.line = incoming;
      t.incoming = 0;
      t.victim = incoming;
      t.valid = true;
    }
  }
}