#include "pf_api.h"

namespace {
constexpr int CONTEXTS = 256;
constexpr int CANDIDATES = 6;
constexpr int PENDING_OBSERVATIONS = 20;
constexpr int LOOKAHEAD_LOADS = 16;
constexpr int RESIDENT_LINES = 64 * 12;
constexpr int EVENT_ENTRIES = 1024;
static const int SUPPORT_THRESHOLD = 3;

struct Candidate {
  uint8_t offset;
  uint8_t count;
  uint8_t useful;
  uint8_t bad;
  uint8_t valid;
};

struct Context {
  uint32_t signature;
  uint8_t valid;
  Candidate candidates[CANDIDATES];
};

struct Observation {
  uint32_t signature;
  uint32_t age;
  uint64_t page;
  uint64_t seen_offsets;
  uint8_t offset;
  uint8_t valid;
};

struct ResidentLine {
  uint64_t line;
  uint8_t valid;
};

struct PrefetchEvent {
  uint64_t line;
  uint32_t signature;
  uint32_t age;
  uint8_t offset;
  uint8_t state; // 0 empty, 1 request pending, 2 filled, 3 used
};

Context context_table[CONTEXTS];
Observation observations[PENDING_OBSERVATIONS];
ResidentLine resident[RESIDENT_LINES];
PrefetchEvent events[EVENT_ENTRIES];
uint32_t load_clock;
uint32_t rolling_signature;
uint32_t signature_events;
uint32_t decay_clock;

inline uint32_t context_index(uint32_t signature) {
  uint32_t x = signature;
  x ^= x >> 11;
  x *= 0x9e3779b1u;
  x ^= x >> 16;
  return x & (CONTEXTS - 1);
}

Context *find_context(uint32_t signature, bool create) {
  Context &c = context_table[context_index(signature)];
  if (!c.valid || c.signature != signature) {
    if (!create) return nullptr;
    memset(&c, 0, sizeof(c));
    c.signature = signature;
    c.valid = 1;
  }
  return &c;
}

inline void sat_inc(uint8_t &v) {
  if (v != 255) ++v;
}

Candidate *find_candidate(Context &c, uint8_t offset, bool create) {
  int empty = -1;
  int weakest = 0;
  int weakest_score = 100000;
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &a = c.candidates[i];
    if (a.valid && a.offset == offset) return &a;
    if (!a.valid && empty < 0) empty = i;
    const int score = 2 * static_cast<int>(a.count) +
                      2 * static_cast<int>(a.useful) -
                      3 * static_cast<int>(a.bad);
    if (score < weakest_score) {
      weakest_score = score;
      weakest = i;
    }
  }
  if (!create) return nullptr;
  const int slot = (empty >= 0) ? empty : weakest;
  Candidate &a = c.candidates[slot];
  memset(&a, 0, sizeof(a));
  a.offset = offset;
  a.valid = 1;
  return &a;
}

void learn_following_offset(uint32_t signature, uint8_t offset) {
  Context *c = find_context(signature, true);
  Candidate *a = find_candidate(*c, offset, true);
  sat_inc(a->count);
}

inline uint32_t event_hash(uint64_t line) {
  uint64_t x = line;
  x ^= x >> 17;
  x *= 0x9e3779b97f4a7c15ull;
  x ^= x >> 29;
  return static_cast<uint32_t>(x) & (EVENT_ENTRIES - 1);
}

PrefetchEvent *find_event(uint64_t line) {
  PrefetchEvent &e = events[event_hash(line)];
  if (e.state == 0 || e.line != line) return nullptr;
  if (static_cast<uint32_t>(load_clock - e.age) > 1024) {
    e.state = 0;
    return nullptr;
  }
  return &e;
}

bool is_resident(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line & 63);
  const int base = static_cast<int>(set) * 12;
  for (int way = 0; way < 12; ++way) {
    const ResidentLine &r = resident[base + way];
    if (r.valid && r.line == line) return true;
  }
  return false;
}

void note_useful(uint64_t line) {
  PrefetchEvent *e = find_event(line);
  if (!e || e->state != 2) return;
  e->state = 3;
  Context *c = find_context(e->signature, false);
  if (!c) return;
  Candidate *a = find_candidate(*c, e->offset, false);
  if (a) sat_inc(a->useful);
}

void note_unused_eviction(uint64_t line) {
  PrefetchEvent *e = find_event(line);
  if (!e) return;
  if (e->state == 2) {
    Context *c = find_context(e->signature, false);
    if (c) {
      Candidate *a = find_candidate(*c, e->offset, false);
      if (a) sat_inc(a->bad);
    }
  }
  e->state = 0;
}

void decay_candidates() {
  for (int i = 0; i < CONTEXTS; ++i) {
    Context &c = context_table[i];
    if (!c.valid) continue;
    for (int j = 0; j < CANDIDATES; ++j) {
      Candidate &a = c.candidates[j];
      if (!a.valid) continue;
      a.count >>= 1;
      a.useful >>= 1;
      a.bad >>= 1;
      if (a.count == 0 && a.useful == 0 && a.bad == 0)
        a.valid = 0;
    }
  }
}

inline uint32_t pc_class(uint64_t ip) {
  uint64_t x = ip;
  x ^= x >> 13;
  x *= 0x9e3779b97f4a7c15ull;
  x ^= x >> 23;
  return static_cast<uint32_t>(x) & 31;
}

} // namespace

void pf_init() {
  memset(context_table, 0, sizeof(context_table));
  memset(observations, 0, sizeof(observations));
  memset(resident, 0, sizeof(resident));
  memset(events, 0, sizeof(events));
  load_clock = 0;
  rolling_signature = 0;
  signature_events = 0;
  decay_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++load_clock;
  if (++decay_clock >= 2048) {
    decay_clock = 0;
    decay_candidates();
  }

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63);
  if (useful_prefetch) note_useful(line);

  // Each earlier context observation learns distinct offsets demanded soon
  // afterward, but only when those demands are in the same physical page.
  for (int i = 0; i < PENDING_OBSERVATIONS; ++i) {
    Observation &o = observations[i];
    if (!o.valid) continue;
    const uint32_t age = static_cast<uint32_t>(load_clock - o.age);
    if (age >= LOOKAHEAD_LOADS) {
      o.valid = 0;
      continue;
    }
    if (o.page != page || o.offset == offset) continue;
    const uint64_t bit = uint64_t(1) << offset;
    if ((o.seen_offsets & bit) == 0) {
      o.seen_offsets |= bit;
      learn_following_offset(o.signature, offset);
    }
  }

  // The signature describes the recent stream before this load. It is the
  // shared phase context used for prediction, independent of the current PC.
  if (signature_events >= 4) {
    Context *c = find_context(rolling_signature, false);
    if (c) {
      int best = -1;
      int best_score = -100000;
      for (int i = 0; i < CANDIDATES; ++i) {
        Candidate &a = c->candidates[i];
        if (!a.valid || a.offset == offset || a.count < SUPPORT_THRESHOLD) continue;
        const uint64_t target = (page << 6) | a.offset;
        if (is_resident(target)) continue;
        PrefetchEvent *existing = find_event(target);
        if (existing && existing->state != 0) continue;
        const int score = 2 * static_cast<int>(a.count) +
                          2 * static_cast<int>(a.useful) -
                          3 * static_cast<int>(a.bad);
        if (score > best_score) {
          best_score = score;
          best = i;
        }
      }

      if (best >= 0 && best_score > 0) {
        Candidate &a = c->candidates[best];
        const uint64_t target = (page << 6) | a.offset;
        const bool strong = (a.count >= 8) ||
                            (a.count >= 5 && a.useful > a.bad);
        const int fill_l1 = strong ? 1 : 0;
        if (prefetch_line(target << 6, fill_l1) != 0) {
          PrefetchEvent &e = events[event_hash(target)];
          e.line = target;
          e.signature = rolling_signature;
          e.offset = a.offset;
          e.age = load_clock;
          e.state = 1;
        }
      }
    }
  }

  Observation &o = observations[load_clock % PENDING_OBSERVATIONS];
  o.signature = rolling_signature;
  o.page = page;
  o.offset = offset;
  o.seen_offsets = uint64_t(1) << offset;
  o.age = load_clock;
  o.valid = (signature_events >= 4) ? 1 : 0;

  const uint32_t token = (pc_class(ip) << 1) | (cache_hit ? 1u : 0u);
  rolling_signature = ((rolling_signature << 6) | token) & 0x00ffffffu;
  if (signature_events < 4) ++signature_events;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;

  if (set >= 0 && set < 64 && way >= 0 && way < 12) {
    const int slot = set * 12 + way;
    if (evicted_addr != 0) {
      const uint64_t old_line = evicted_addr >> 6;
      if (resident[slot].valid && resident[slot].line == old_line)
        resident[slot].valid = 0;
    }
    resident[slot].line = line;
    resident[slot].valid = 1;
  }

  if (evicted_addr != 0) note_unused_eviction(evicted_addr >> 6);

  if (prefetch) {
    PrefetchEvent *e = find_event(line);
    if (e) {
      e->state = 2;
      e->age = load_clock;
    } else {
      PrefetchEvent &fresh = events[event_hash(line)];
      fresh.line = line;
      fresh.signature = 0xffffffffu;
      fresh.offset = static_cast<uint8_t>(line & 63);
      fresh.age = load_clock;
      fresh.state = 2;
    }
  }
}