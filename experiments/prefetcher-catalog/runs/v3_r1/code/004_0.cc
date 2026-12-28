#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t PHASES_PER_SET = 4;
constexpr uint32_t GHOSTS_PER_SET = 8;
constexpr uint32_t HISTORY_LENGTH = 3;
constexpr uint32_t PHASE_LIFETIME = 64;
constexpr uint32_t GHOST_LIFETIME = 24;

struct SetState {
  uint64_t history[HISTORY_LENGTH];
  uint32_t turnovers;
  uint8_t history_count;
  uint8_t replace_hand;
};

struct PhaseRecord {
  uint64_t signature;
  uint64_t target_line;
  uint32_t last_turnover;
  uint8_t confidence;
  uint8_t valid;
};

struct GhostEntry {
  uint64_t line;
  uint32_t inserted_turnover;
  uint8_t valid;
  uint8_t pending;
};

SetState sets[NUM_SETS];
PhaseRecord phases[NUM_SETS][PHASES_PER_SET];
GhostEntry ghosts[NUM_SETS][GHOSTS_PER_SET];

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

uint64_t phase_signature(const SetState &s) {
  if (s.history_count < 2) return 0;
  uint64_t h = mix64(s.history[0] ^ 0x9e3779b97f4a7c15ULL);
  h = mix64(h ^ (s.history[1] + 0x517cc1b727220a95ULL));
  if (s.history_count >= 3)
    h = mix64(h ^ (s.history[2] + 0x6eed0e9da4d94a4fULL));
  return mix64(h ^ static_cast<uint64_t>(s.history_count));
}

void expire_ghosts(uint32_t set) {
  SetState &s = sets[set];
  for (uint32_t i = 0; i < GHOSTS_PER_SET; ++i) {
    GhostEntry &g = ghosts[set][i];
    if (g.valid && s.turnovers - g.inserted_turnover > GHOST_LIFETIME)
      g.valid = 0;
  }
}

int find_ghost(uint32_t set, uint64_t line) {
  expire_ghosts(set);
  for (uint32_t i = 0; i < GHOSTS_PER_SET; ++i) {
    if (ghosts[set][i].valid && ghosts[set][i].line == line)
      return static_cast<int>(i);
  }
  return -1;
}

void remove_ghost(uint32_t set, uint64_t line) {
  const int index = find_ghost(set, line);
  if (index >= 0) ghosts[set][static_cast<uint32_t>(index)].valid = 0;
}

void insert_ghost(uint32_t set, uint64_t line) {
  expire_ghosts(set);
  int choice = -1;
  uint32_t oldest_age = 0;
  for (uint32_t i = 0; i < GHOSTS_PER_SET; ++i) {
    GhostEntry &g = ghosts[set][i];
    if (g.valid && g.line == line) {
      choice = static_cast<int>(i);
      break;
    }
    if (!g.valid) {
      choice = static_cast<int>(i);
      break;
    }
    const uint32_t age = sets[set].turnovers - g.inserted_turnover;
    if (choice < 0 || age > oldest_age) {
      choice = static_cast<int>(i);
      oldest_age = age;
    }
  }
  GhostEntry &g = ghosts[set][static_cast<uint32_t>(choice)];
  g.line = line;
  g.inserted_turnover = sets[set].turnovers;
  g.valid = 1;
  g.pending = 0;
}

PhaseRecord *find_phase(uint32_t set, uint64_t signature) {
  if (signature == 0) return nullptr;
  SetState &s = sets[set];
  for (uint32_t i = 0; i < PHASES_PER_SET; ++i) {
    PhaseRecord &p = phases[set][i];
    if (p.valid && s.turnovers - p.last_turnover > PHASE_LIFETIME)
      p.valid = 0;
    if (p.valid && p.signature == signature) return &p;
  }
  return nullptr;
}

void learn_phase(uint32_t set, uint64_t signature, uint64_t target_line) {
  if (signature == 0) return;
  SetState &s = sets[set];
  PhaseRecord *p = find_phase(set, signature);
  if (p != nullptr) {
    if (p->target_line == target_line) {
      if (p->confidence < 7) ++p->confidence;
    } else {
      // A different ghost return under the same phase invalidates the old prediction.
      p->target_line = target_line;
      p->confidence = 1;
    }
    p->last_turnover = s.turnovers;
    return;
  }

  uint32_t slot = PHASES_PER_SET;
  for (uint32_t i = 0; i < PHASES_PER_SET; ++i) {
    if (!phases[set][i].valid) {
      slot = i;
      break;
    }
  }
  if (slot == PHASES_PER_SET) {
    slot = s.replace_hand % PHASES_PER_SET;
    s.replace_hand = static_cast<uint8_t>((s.replace_hand + 1) % PHASES_PER_SET);
  }
  PhaseRecord &fresh = phases[set][slot];
  fresh.signature = signature;
  fresh.target_line = target_line;
  fresh.last_turnover = s.turnovers;
  fresh.confidence = 1;
  fresh.valid = 1;
}

void record_eviction(uint32_t set, uint64_t evicted_line) {
  SetState &s = sets[set];
  ++s.turnovers;
  s.history[0] = s.history[1];
  s.history[1] = s.history[2];
  s.history[2] = evicted_line;
  if (s.history_count < HISTORY_LENGTH) ++s.history_count;
  insert_ghost(set, evicted_line);
  expire_ghosts(set);
}
} // namespace

void pf_init() {
  memset(sets, 0, sizeof(sets));
  memset(phases, 0, sizeof(phases));
  memset(ghosts, 0, sizeof(ghosts));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line & (NUM_SETS - 1));
  const uint64_t signature = phase_signature(sets[set]);
  const int ghost_index = find_ghost(set, line);

  // A ghost demand is the training signal: this replacement phase preceded
  // the return of a line known to have been evicted from this set.
  if (ghost_index >= 0) {
    learn_phase(set, signature, line);
    ghosts[set][static_cast<uint32_t>(ghost_index)].valid = 0;
    return;
  }

  PhaseRecord *p = find_phase(set, signature);
  if (p == nullptr) return;

  // A demand for the learned target validates the phase association, including
  // a demand that arrives after its prefetch has already filled.
  if (p->target_line == line) {
    if (p->confidence < 7) ++p->confidence;
    p->last_turnover = sets[set].turnovers;
    if (useful_prefetch) return;
    return;
  }

  if (p->confidence < 2) return;
  const int target_ghost = find_ghost(set, p->target_line);
  if (target_ghost < 0) return;
  GhostEntry &g = ghosts[set][static_cast<uint32_t>(target_ghost)];
  if (g.pending) return;

  if (prefetch_line(p->target_line << 6, 1) != 0)
    g.pending = 1;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)way;
  (void)prefetch;
  const uint64_t line = addr >> 6;
  uint32_t actual_set = static_cast<uint32_t>(set);
  if (actual_set >= NUM_SETS)
    actual_set = static_cast<uint32_t>(line & (NUM_SETS - 1));

  // The incoming line is no longer a ghost; an eviction adds the displaced
  // line and advances this set's replacement-event fingerprint.
  remove_ghost(actual_set, line);
  if (evicted_addr != 0)
    record_eviction(actual_set, evicted_addr >> 6);
}