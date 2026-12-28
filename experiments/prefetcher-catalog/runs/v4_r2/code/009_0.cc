#include "pf_api.h"

namespace {
#define XCLASS_COOLDOWN 128

constexpr int NUM_SETS = 64;
constexpr int NUM_CLASSES = 16;
constexpr int CANDIDATES = 3;
constexpr int LEDGER_SIZE = 2048;
constexpr int DIR_SIZE = 2048;

struct Victim {
  uint64_t line;
  uint8_t evictor;
  uint8_t band;
  bool valid;
};

struct Candidate {
  uint64_t line;
  uint64_t last_issue;
  uint8_t evictor;
  uint8_t band;
  uint8_t reuses;
  bool valid;
};

struct LineState {
  uint64_t line;
  int8_t issuer;
  uint8_t state; // 1: request in flight, 2: prefetched resident, 3: demand resident
  bool valid;
};

Victim victims[LEDGER_SIZE];
Candidate candidates[NUM_SETS][NUM_CLASSES][CANDIDATES];
uint8_t pair_reuses[NUM_SETS][NUM_CLASSES][NUM_CLASSES];
LineState line_states[DIR_SIZE];
uint8_t last_class[NUM_SETS];
uint8_t set_pressure[NUM_SETS];
uint64_t set_ops[NUM_SETS];
int8_t class_utility[NUM_CLASSES];
uint64_t load_clock;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

uint32_t line_hash(uint64_t line, uint32_t size) {
  return static_cast<uint32_t>(mix64(line) % size);
}

uint8_t pc_class(uint64_t ip) {
  uint64_t h = mix64(ip >> 2);
  return static_cast<uint8_t>(h & (NUM_CLASSES - 1));
}

void adjust_utility(uint8_t cls, int delta) {
  int v = static_cast<int>(class_utility[cls]) + delta;
  if (v > 31) v = 31;
  if (v < -31) v = -31;
  class_utility[cls] = static_cast<int8_t>(v);
}

LineState* find_line_state(uint64_t line) {
  LineState &e = line_states[line_hash(line, DIR_SIZE)];
  return e.valid && e.line == line ? &e : nullptr;
}

void set_line_state(uint64_t line, uint8_t state, int issuer) {
  LineState &e = line_states[line_hash(line, DIR_SIZE)];
  e.line = line;
  e.state = state;
  e.issuer = static_cast<int8_t>(issuer);
  e.valid = true;
}

void train_reuse(uint64_t line, uint8_t set, uint8_t requester, const Victim &v) {
  if (v.evictor == requester) return;

  uint8_t &pair = pair_reuses[set][v.evictor][requester];
  if (pair < 15) ++pair;
  adjust_utility(requester, 1);
  adjust_utility(v.evictor, -1);

  Candidate *slot = nullptr;
  Candidate *replacement = &candidates[set][requester][0];
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &c = candidates[set][requester][i];
    if (c.valid && c.line == line) {
      slot = &c;
      break;
    }
    if (!c.valid) {
      replacement = &c;
    } else if (replacement->valid && c.reuses < replacement->reuses) {
      replacement = &c;
    }
  }
  if (slot == nullptr) {
    slot = replacement;
    slot->line = line;
    slot->last_issue = 0;
    slot->evictor = v.evictor;
    slot->band = v.band;
    slot->reuses = 1;
    slot->valid = true;
  } else {
    if (slot->reuses < 15) ++slot->reuses;
    slot->band = v.band;
    if (pair_reuses[set][v.evictor][requester] >=
        pair_reuses[set][slot->evictor][requester]) {
      slot->evictor = v.evictor;
    }
  }
}

void record_victim_reuse(uint64_t line, uint8_t set, uint8_t requester) {
  Victim &v = victims[line_hash(line, LEDGER_SIZE)];
  if (v.valid && v.line == line) {
    train_reuse(line, set, requester, v);
    v.valid = false;
  }
}

void issue_candidate(uint8_t set, uint8_t cls, uint8_t band, uint64_t current_line) {
  if (class_utility[cls] < -8) return;

  Candidate *best = nullptr;
  int best_score = -1;
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &c = candidates[set][cls][i];
    if (!c.valid || c.line == current_line || c.reuses < 2) continue;
    int diff = static_cast<int>(band) - static_cast<int>(c.band);
    if (diff < 0) diff = -diff;
    if (diff > 1) continue;
    if (pair_reuses[set][c.evictor][cls] < 2) continue;
    if (load_clock - c.last_issue < XCLASS_COOLDOWN) continue;

    LineState *state = find_line_state(c.line);
    if (state != nullptr && state->state != 0) continue;

    int score = static_cast<int>(c.reuses) * 4 +
                static_cast<int>(pair_reuses[set][c.evictor][cls]);
    if (score > best_score) {
      best_score = score;
      best = &c;
    }
  }

  if (best != nullptr && prefetch_line(best->line << 6, 1) != 0) {
    best->last_issue = load_clock;
    set_line_state(best->line, 1, cls);
  }
}
} // namespace

void pf_init() {
  memset(victims, 0, sizeof(victims));
  memset(candidates, 0, sizeof(candidates));
  memset(pair_reuses, 0, sizeof(pair_reuses));
  memset(line_states, 0, sizeof(line_states));
  memset(last_class, 0, sizeof(last_class));
  memset(set_pressure, 0, sizeof(set_pressure));
  memset(set_ops, 0, sizeof(set_ops));
  memset(class_utility, 0, sizeof(class_utility));
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++load_clock;
  uint64_t line = addr >> 6;
  uint8_t set = static_cast<uint8_t>(line & (NUM_SETS - 1));
  uint8_t cls = pc_class(ip);

  ++set_ops[set];
  if ((set_ops[set] & 15ULL) == 0 && set_pressure[set] > 0) --set_pressure[set];

  record_victim_reuse(line, set, cls);

  LineState *state = find_line_state(line);
  if (useful_prefetch && state != nullptr && state->issuer >= 0) {
    adjust_utility(static_cast<uint8_t>(state->issuer), 3);
  }
  if (cache_hit) set_line_state(line, 3, -1);

  last_class[set] = cls;
  uint8_t band = static_cast<uint8_t>(set_pressure[set] >> 2);
  issue_candidate(set, cls, band, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= NUM_SETS) return;
  uint8_t s = static_cast<uint8_t>(set);

  if (evicted_addr != 0) {
    uint64_t evicted_line = evicted_addr >> 6;
    LineState *old_state = find_line_state(evicted_line);
    if (old_state != nullptr) {
      if (old_state->state == 2 && old_state->issuer >= 0) {
        adjust_utility(static_cast<uint8_t>(old_state->issuer), -3);
      }
      old_state->valid = false;
    }

    Victim &v = victims[line_hash(evicted_line, LEDGER_SIZE)];
    v.line = evicted_line;
    v.evictor = last_class[s];
    v.band = static_cast<uint8_t>(set_pressure[s] >> 2);
    v.valid = true;
  }

  if (set_pressure[s] < 15) ++set_pressure[s];

  uint64_t line = addr >> 6;
  if (prefetch) {
    LineState *existing = find_line_state(line);
    int issuer = existing != nullptr && existing->state == 1 ? existing->issuer : -1;
    set_line_state(line, 2, issuer);
  } else {
    set_line_state(line, 3, -1);
  }
}