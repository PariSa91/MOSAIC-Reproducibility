#include "pf_api.h"

namespace {
constexpr uint32_t PHASE_COUNT = 256;
constexpr uint32_t CANDIDATES = 3;
constexpr uint32_t SETS = 64;
constexpr uint32_t WAYS = 12;
constexpr uint32_t SIG_EVENTS = 4;
constexpr uint32_t CONTEXTS = 4;
constexpr uint32_t PENDING_COUNT = 64;
constexpr uint64_t SIG_MASK = (1ULL << (7 * SIG_EVENTS)) - 1;

struct Candidate {
  uint64_t line;
  int8_t score;
  uint8_t support;
};

struct PhaseEntry {
  uint64_t signature;
  uint32_t last_attempt;
  uint16_t occurrences;
  uint8_t valid;
  Candidate candidate[CANDIDATES];
};

struct SlotEntry {
  uint64_t line;
  uint8_t valid;
  uint8_t prefetched;
  uint8_t used;
};

struct PendingEntry {
  uint64_t line;
  uint32_t issued_at;
  uint8_t valid;
};

PhaseEntry phases[PHASE_COUNT];
SlotEntry slots[SETS][WAYS];
PendingEntry pending[PENDING_COUNT];
uint64_t signature_history[8];
uint32_t signature_history_count;
uint32_t signature_history_pos;
uint64_t rolling_signature;
uint32_t events_seen;
uint32_t demand_ordinal;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

PhaseEntry* get_phase(uint64_t signature, bool create) {
  PhaseEntry& e = phases[mix64(signature) & (PHASE_COUNT - 1)];
  if (!e.valid || e.signature != signature) {
    if (!create) return nullptr;
    memset(&e, 0, sizeof(e));
    e.signature = signature;
    e.valid = 1;
  }
  return &e;
}

bool is_resident(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line & (SETS - 1));
  for (uint32_t w = 0; w < WAYS; ++w)
    if (slots[set][w].valid && slots[set][w].line == line) return true;
  return false;
}

bool is_pending(uint64_t line) {
  for (uint32_t i = 0; i < PENDING_COUNT; ++i) {
    if (pending[i].valid && pending[i].line == line) {
      if (demand_ordinal - pending[i].issued_at > 2048) {
        pending[i].valid = 0;
        continue;
      }
      return true;
    }
  }
  return false;
}

void remove_pending(uint64_t line) {
  for (uint32_t i = 0; i < PENDING_COUNT; ++i)
    if (pending[i].valid && pending[i].line == line) pending[i].valid = 0;
}

void add_pending(uint64_t line) {
  uint32_t victim = 0;
  for (uint32_t i = 0; i < PENDING_COUNT; ++i) {
    if (!pending[i].valid) {
      victim = i;
      break;
    }
    if (pending[i].issued_at < pending[victim].issued_at) victim = i;
  }
  pending[victim].line = line;
  pending[victim].issued_at = demand_ordinal;
  pending[victim].valid = 1;
}

void adjust_target(uint64_t line, int change) {
  for (uint32_t p = 0; p < PHASE_COUNT; ++p) {
    if (!phases[p].valid) continue;
    for (uint32_t c = 0; c < CANDIDATES; ++c) {
      Candidate& candidate = phases[p].candidate[c];
      if (candidate.support && candidate.line == line) {
        int score = static_cast<int>(candidate.score) + change;
        if (score > 7) score = 7;
        if (score < -8) score = -8;
        candidate.score = static_cast<int8_t>(score);
      }
    }
  }
}

void train_target(uint64_t signature, uint64_t line) {
  PhaseEntry* phase = get_phase(signature, true);
  Candidate* choice = nullptr;
  for (uint32_t i = 0; i < CANDIDATES; ++i) {
    Candidate& c = phase->candidate[i];
    if (c.support && c.line == line) {
      choice = &c;
      break;
    }
    if (!c.support && !choice) choice = &c;
  }
  if (!choice) {
    choice = &phase->candidate[0];
    for (uint32_t i = 1; i < CANDIDATES; ++i) {
      Candidate& c = phase->candidate[i];
      if (c.score < choice->score ||
          (c.score == choice->score && c.support < choice->support))
        choice = &c;
    }
    if (choice->score > 0) return;
    memset(choice, 0, sizeof(*choice));
  }
  if (!choice->support) choice->line = line;
  if (choice->line != line) return;
  if (choice->support < 15) ++choice->support;
  if (choice->score < 7) ++choice->score;
}

void remember_signature(uint64_t signature) {
  signature_history[signature_history_pos] = signature;
  signature_history_pos = (signature_history_pos + 1) % 8;
  if (signature_history_count < 8) ++signature_history_count;
}

uint64_t recent_signature(uint32_t back) {
  const uint32_t index = (signature_history_pos + 8 - 1 - back) % 8;
  return signature_history[index];
}

void learn_miss_targets(uint64_t current_signature, uint64_t line) {
  if (events_seen < SIG_EVENTS) return;
  uint64_t seen[CONTEXTS];
  uint32_t count = 0;
  seen[count++] = current_signature;
  const uint32_t prior = signature_history_count < CONTEXTS - 1
                             ? signature_history_count
                             : CONTEXTS - 1;
  for (uint32_t i = 0; i < prior; ++i) {
    const uint64_t key = recent_signature(i);
    bool duplicate = false;
    for (uint32_t j = 0; j < count; ++j)
      if (seen[j] == key) duplicate = true;
    if (!duplicate) seen[count++] = key;
  }
  for (uint32_t i = 0; i < count; ++i) train_target(seen[i], line);
}

void try_phase_prefetch(uint64_t signature) {
  if (events_seen < SIG_EVENTS) return;
  PhaseEntry* phase = get_phase(signature, false);
  if (!phase || phase->occurrences < 2) return;

  Candidate* best = nullptr;
  for (uint32_t i = 0; i < CANDIDATES; ++i) {
    Candidate& c = phase->candidate[i];
    if (c.support < 2 || c.score <= 0 || is_resident(c.line) || is_pending(c.line))
      continue;
    if (!best || c.score > best->score ||
        (c.score == best->score && c.support > best->support))
      best = &c;
  }
  if (!best || demand_ordinal - phase->last_attempt < 8) return;

  phase->last_attempt = demand_ordinal;
  if (prefetch_line(best->line << 6, 1) != 0) add_pending(best->line);
}
} // namespace

void pf_init() {
  memset(phases, 0, sizeof(phases));
  memset(slots, 0, sizeof(slots));
  memset(pending, 0, sizeof(pending));
  memset(signature_history, 0, sizeof(signature_history));
  signature_history_count = 0;
  signature_history_pos = 0;
  rolling_signature = 0;
  events_seen = 0;
  demand_ordinal = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++demand_ordinal;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line & (SETS - 1));
  const uint64_t signature = rolling_signature;
  const bool signature_ready = events_seen >= SIG_EVENTS;

  if (useful_prefetch) {
    adjust_target(line, 2);
    const uint32_t s = set;
    for (uint32_t w = 0; w < WAYS; ++w)
      if (slots[s][w].valid && slots[s][w].line == line) slots[s][w].used = 1;
  }
  if (!cache_hit || useful_prefetch) remove_pending(line);

  if (signature_ready) {
    PhaseEntry* phase = get_phase(signature, true);
    if (phase->occurrences < 65535) ++phase->occurrences;
    try_phase_prefetch(signature);
    if (!cache_hit) learn_miss_targets(signature, line);
    remember_signature(signature);
  }

  const uint64_t token = static_cast<uint64_t>(set) | (cache_hit ? 0ULL : 64ULL);
  rolling_signature = ((rolling_signature << 7) | token) & SIG_MASK;
  if (events_seen < SIG_EVENTS) ++events_seen;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  if (set < 0 || set >= static_cast<int>(SETS) ||
      way < 0 || way >= static_cast<int>(WAYS)) return;

  const uint32_t s = static_cast<uint32_t>(set);
  const uint32_t w = static_cast<uint32_t>(way);
  SlotEntry& slot = slots[s][w];
  if (evicted_addr != 0 && slot.valid &&
      slot.line == (evicted_addr >> 6)) {
    if (slot.prefetched && !slot.used) adjust_target(slot.line, -2);
    remove_pending(slot.line);
  }

  slot.line = addr >> 6;
  slot.valid = 1;
  slot.prefetched = prefetch ? 1 : 0;
  slot.used = 0;
  remove_pending(slot.line);
}