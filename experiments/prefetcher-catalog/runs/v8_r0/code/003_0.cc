#include "pf_api.h"

namespace {
#define COHORT_WINDOW 16

const int KEY_ENTRIES = 128;
const int EDGES_PER_KEY = 4;
const int PENDING_ENTRIES = 256;
const int SETS = 64;
const int WAYS = 12;
const int MAX_COHORT_MEMBERS = 16;
const uint64_t PENDING_LIFETIME = 512;

struct Edge {
  uint64_t line;
  uint8_t recurrence;
  uint8_t useful;
  uint8_t waste;
  bool valid;
};

struct KeyEntry {
  uint64_t line;
  bool valid;
  Edge edges[EDGES_PER_KEY];
};

struct Pending {
  uint64_t line;
  uint64_t source;
  uint64_t event;
  bool valid;
  bool tracked;
};

struct FillSlot {
  uint64_t line;
  bool valid;
  bool prefetched;
};

KeyEntry keys[KEY_ENTRIES];
Pending pending[PENDING_ENTRIES];
FillSlot fill_slots[SETS * WAYS];
uint64_t cohort[MAX_COHORT_MEMBERS];
int cohort_size = 0;
uint64_t load_events = 0;

uint64_t hash_line(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

KeyEntry *find_key(uint64_t line) {
  KeyEntry &e = keys[hash_line(line) & (KEY_ENTRIES - 1)];
  return (e.valid && e.line == line) ? &e : nullptr;
}

KeyEntry &get_key(uint64_t line) {
  KeyEntry &e = keys[hash_line(line) & (KEY_ENTRIES - 1)];
  if (!e.valid || e.line != line) {
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.line = line;
  }
  return e;
}

int edge_strength(const Edge &e) {
  return 2 * static_cast<int>(e.recurrence) +
         3 * static_cast<int>(e.useful) -
         4 * static_cast<int>(e.waste);
}

Edge &get_edge(KeyEntry &key, uint64_t line) {
  for (int i = 0; i < EDGES_PER_KEY; ++i)
    if (key.edges[i].valid && key.edges[i].line == line)
      return key.edges[i];

  int victim = 0;
  for (int i = 0; i < EDGES_PER_KEY; ++i) {
    if (!key.edges[i].valid) {
      victim = i;
      break;
    }
    if (edge_strength(key.edges[i]) < edge_strength(key.edges[victim]))
      victim = i;
  }
  Edge &e = key.edges[victim];
  memset(&e, 0, sizeof(e));
  e.valid = true;
  e.line = line;
  return e;
}

void update_recurrence(uint64_t source, uint64_t other) {
  KeyEntry &key = get_key(source);
  Edge &edge = get_edge(key, other);
  if (edge.recurrence < 15) ++edge.recurrence;
}

void update_outcome(uint64_t source, uint64_t destination, bool useful) {
  KeyEntry *key = find_key(source);
  if (!key) return;
  for (int i = 0; i < EDGES_PER_KEY; ++i) {
    Edge &edge = key->edges[i];
    if (edge.valid && edge.line == destination) {
      uint8_t &count = useful ? edge.useful : edge.waste;
      if (count < 15) ++count;
      return;
    }
  }
}

void add_to_cohort(uint64_t line) {
  for (int i = 0; i < cohort_size; ++i)
    if (cohort[i] == line) return;
  if (cohort_size < MAX_COHORT_MEMBERS)
    cohort[cohort_size++] = line;
}

void finish_cohort() {
  for (int i = 0; i < cohort_size; ++i) {
    for (int j = i + 1; j < cohort_size; ++j) {
      update_recurrence(cohort[i], cohort[j]);
      update_recurrence(cohort[j], cohort[i]);
    }
  }
  cohort_size = 0;
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    Pending &p = pending[i];
    if (p.valid && load_events - p.event > PENDING_LIFETIME)
      p.valid = false;
    if (p.valid && p.line == line) return i;
  }
  return -1;
}

void remember_request(uint64_t line, uint64_t source, bool tracked) {
  int free_slot = -1;
  int oldest_slot = 0;
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    Pending &p = pending[i];
    if (p.valid && p.line == line) {
      free_slot = i;
      break;
    }
    if (!p.valid && free_slot < 0) free_slot = i;
    if (pending[i].event < pending[oldest_slot].event) oldest_slot = i;
  }
  if (free_slot < 0) free_slot = oldest_slot;
  Pending &p = pending[free_slot];
  p.line = line;
  p.source = source;
  p.event = load_events;
  p.valid = true;
  p.tracked = tracked;
}

bool resident_in_l1(uint64_t line) {
  int set = static_cast<int>(line & (SETS - 1));
  int base = set * WAYS;
  for (int way = 0; way < WAYS; ++way) {
    const FillSlot &slot = fill_slots[base + way];
    if (slot.valid && slot.line == line) return true;
  }
  return false;
}
}

void pf_init() {
  memset(keys, 0, sizeof(keys));
  memset(pending, 0, sizeof(pending));
  memset(fill_slots, 0, sizeof(fill_slots));
  memset(cohort, 0, sizeof(cohort));
  cohort_size = 0;
  load_events = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  uint64_t line = addr >> 6;

  if (useful_prefetch) {
    int pidx = find_pending(line);
    if (pidx >= 0) {
      Pending &p = pending[pidx];
      if (p.tracked) update_outcome(p.source, line, true);
      p.valid = false;
    }
  }

  ++load_events;
  if (load_events % COHORT_WINDOW == 0) finish_cohort();

  KeyEntry *key = find_key(line);
  if (!key) return;

  bool tried[EDGES_PER_KEY] = {};
  int issued = 0;
  while (issued < 2) {
    int best = -1;
    int best_strength = -2147483647;
    for (int i = 0; i < EDGES_PER_KEY; ++i) {
      const Edge &e = key->edges[i];
      if (tried[i] || !e.valid || e.recurrence < 2 || e.waste > e.useful)
        continue;
      int strength = edge_strength(e);
      if (strength > best_strength) {
        best_strength = strength;
        best = i;
      }
    }
    if (best < 0) break;
    tried[best] = true;

    const Edge &edge = key->edges[best];
    uint64_t destination = edge.line;
    if (destination == line || resident_in_l1(destination) ||
        find_pending(destination) >= 0)
      continue;

    bool high_confidence = edge.recurrence >= 4 && edge.useful > edge.waste;
    int accepted = prefetch_line(destination << 6, high_confidence ? 1 : 0);
    if (accepted) {
      remember_request(destination, line, high_confidence);
      ++issued;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  uint64_t line = addr >> 6;

  if (set >= 0 && set < SETS && way >= 0 && way < WAYS) {
    FillSlot &slot = fill_slots[set * WAYS + way];
    if (evicted_addr != 0 && slot.valid && slot.line == (evicted_addr >> 6) && slot.prefetched) {
      uint64_t evicted_line = evicted_addr >> 6;
      int pidx = find_pending(evicted_line);
      if (pidx >= 0) {
        Pending &p = pending[pidx];
        if (p.tracked) update_outcome(p.source, evicted_line, false);
        p.valid = false;
      }
    }
    slot.line = line;
    slot.valid = true;
    slot.prefetched = (prefetch != 0);
  }

  if (!prefetch) add_to_cohort(line);
}