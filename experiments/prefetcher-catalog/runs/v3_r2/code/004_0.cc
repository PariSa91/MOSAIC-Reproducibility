#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t HISTORY_LEN = 8;
constexpr uint32_t TRANSITIONS_PER_SET = 8;
constexpr uint32_t LINE_STATE_ENTRIES = 512;

struct Transition {
  uint64_t first;
  uint64_t second;
  uint64_t next;
  uint16_t generation;
  uint8_t confidence;
  uint8_t utility;
  uint8_t unused_evictions;
  uint8_t valid;
};
static_assert(sizeof(Transition) == 32, "transition layout");

struct LineState {
  uint64_t tag;
  uint16_t owner;
  uint16_t generation;
  uint8_t flags; // bit 0 resident, bit 1 outstanding, bit 2 prefetched, bit 3 used
  uint8_t padding[3];
};
static_assert(sizeof(LineState) == 16, "line-state layout");

uint64_t victim_history[NUM_SETS][HISTORY_LEN];
uint8_t history_head[NUM_SETS];
uint8_t history_count[NUM_SETS];
Transition transitions[NUM_SETS][TRANSITIONS_PER_SET];
LineState line_states[LINE_STATE_ENTRIES];
uint8_t set_degree[NUM_SETS];

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

uint32_t line_state_index(uint64_t line) {
  return static_cast<uint32_t>(mix64(line)) & (LINE_STATE_ENTRIES - 1);
}

LineState *find_line_state(uint64_t line) {
  LineState &s = line_states[line_state_index(line)];
  return s.tag == line + 1 ? &s : nullptr;
}

LineState &get_line_state(uint64_t line) {
  LineState &s = line_states[line_state_index(line)];
  if (s.tag != line + 1) {
    memset(&s, 0, sizeof(s));
    s.tag = line + 1;
  }
  return s;
}

uint64_t history_from_newest(uint32_t set, uint32_t back) {
  const uint32_t newest = (history_head[set] + HISTORY_LEN - 1) % HISTORY_LEN;
  return victim_history[set][(newest + HISTORY_LEN - back) % HISTORY_LEN];
}

Transition *find_transition(uint32_t set, uint64_t first, uint64_t second,
                            uint64_t next) {
  for (uint32_t i = 0; i < TRANSITIONS_PER_SET; ++i) {
    Transition &t = transitions[set][i];
    if (t.valid && t.first == first && t.second == second && t.next == next)
      return &t;
  }
  return nullptr;
}

uint32_t transition_quality(const Transition &t) {
  return static_cast<uint32_t>(t.confidence) * 3u +
         static_cast<uint32_t>(t.utility) * 2u -
         static_cast<uint32_t>(t.unused_evictions) * 2u;
}

Transition &allocate_transition(uint32_t set, uint64_t first, uint64_t second,
                                uint64_t next) {
  uint32_t slot = 0;
  bool found_free = false;
  uint32_t weakest_quality = 0xffffffffu;
  for (uint32_t i = 0; i < TRANSITIONS_PER_SET; ++i) {
    Transition &t = transitions[set][i];
    if (!t.valid) {
      slot = i;
      found_free = true;
      break;
    }
    const uint32_t quality = transition_quality(t);
    if (quality < weakest_quality) {
      weakest_quality = quality;
      slot = i;
    }
  }

  Transition &t = transitions[set][slot];
  uint16_t generation = static_cast<uint16_t>(t.generation + 1);
  if (generation == 0) generation = 1;
  memset(&t, 0, sizeof(t));
  t.first = first;
  t.second = second;
  t.next = next;
  t.generation = generation;
  t.valid = 1;
  // Free slots and replacements both begin with only one observation.
  (void)found_free;
  return t;
}

void train_victim_transition(uint32_t set, uint64_t victim) {
  if (history_count[set] < 2) return;
  const uint64_t first = history_from_newest(set, 1);
  const uint64_t second = history_from_newest(set, 0);
  Transition *t = find_transition(set, first, second, victim);
  if (t == nullptr) {
    t = &allocate_transition(set, first, second, victim);
  } else if (t->confidence < 7) {
    ++t->confidence;
  }
}

void append_victim(uint32_t set, uint64_t victim) {
  victim_history[set][history_head[set]] = victim;
  history_head[set] = static_cast<uint8_t>((history_head[set] + 1) % HISTORY_LEN);
  if (history_count[set] < HISTORY_LEN) ++history_count[set];
}

void train_demand_reuse(uint32_t set, uint64_t line) {
  // A demand miss matching a recent victim validates the transition that
  // produced that victim. Search newest-first to use its latest occurrence.
  const uint32_t count = history_count[set];
  for (uint32_t back = 0; back < count; ++back) {
    if (history_from_newest(set, back) != line || back + 2 >= count) continue;
    const uint64_t first = history_from_newest(set, back + 2);
    const uint64_t second = history_from_newest(set, back + 1);
    Transition *t = find_transition(set, first, second, line);
    if (t != nullptr) {
      if (t->utility < 15) ++t->utility;
      t->unused_evictions = 0;
    }
    break;
  }
}

void reward_owner(uint16_t owner, uint16_t generation, bool useful) {
  const uint32_t set = owner / TRANSITIONS_PER_SET;
  const uint32_t slot = owner % TRANSITIONS_PER_SET;
  if (set >= NUM_SETS) return;
  Transition &t = transitions[set][slot];
  if (!t.valid || t.generation != generation) return;
  if (useful) {
    if (t.utility < 15) ++t.utility;
    if (t.confidence < 7) ++t.confidence;
    t.unused_evictions = 0;
    set_degree[set] = 2;
  } else {
    if (t.utility > 0) --t.utility;
    if (t.confidence > 0) --t.confidence;
    if (t.unused_evictions < 15) ++t.unused_evictions;
  }
}

Transition *best_transition(uint32_t set, uint64_t first, uint64_t second,
                            uint32_t *slot_out) {
  Transition *best = nullptr;
  uint32_t best_slot = 0;
  int best_score = -1;
  for (uint32_t i = 0; i < TRANSITIONS_PER_SET; ++i) {
    Transition &t = transitions[set][i];
    if (!t.valid || t.first != first || t.second != second ||
        t.confidence < 2 || t.utility == 0)
      continue;
    const int score = static_cast<int>(t.confidence) * 4 +
                      static_cast<int>(t.utility) -
                      static_cast<int>(t.unused_evictions) * 2;
    if (score > best_score) {
      best = &t;
      best_slot = i;
      best_score = score;
    }
  }
  if (best != nullptr) *slot_out = best_slot;
  return best;
}

bool candidate_is_tracked(uint64_t line) {
  LineState *s = find_line_state(line);
  return s != nullptr && (s->flags & 3) != 0;
}

bool issue_candidate(uint32_t set, uint32_t slot, Transition &t,
                     uint64_t line, uint64_t demand_line) {
  if (line == demand_line || candidate_is_tracked(line)) return false;
  if (prefetch_line(line << 6, 1) == 0) return false;

  LineState &s = get_line_state(line);
  s.owner = static_cast<uint16_t>(set * TRANSITIONS_PER_SET + slot);
  s.generation = t.generation;
  s.flags = static_cast<uint8_t>((s.flags & ~uint8_t(9)) | 2);
  return true;
}

void predict_from_set(uint32_t set, uint64_t demand_line) {
  if (history_count[set] < 2) return;
  const uint64_t first = history_from_newest(set, 1);
  const uint64_t second = history_from_newest(set, 0);
  uint32_t first_slot = 0;
  Transition *first_t = best_transition(set, first, second, &first_slot);
  if (first_t == nullptr) return;

  const uint64_t candidate1 = first_t->next;
  issue_candidate(set, first_slot, *first_t, candidate1, demand_line);

  if (set_degree[set] < 2) return;
  uint32_t second_slot = 0;
  Transition *second_t = best_transition(set, second, candidate1, &second_slot);
  if (second_t == nullptr || second_t->next == candidate1) return;
  issue_candidate(set, second_slot, *second_t, second_t->next, demand_line);
}

void mark_evicted(uint64_t victim_line) {
  LineState *s = find_line_state(victim_line);
  if (s != nullptr && (s->flags & 1)) {
    if ((s->flags & 4) && !(s->flags & 8))
      reward_owner(s->owner, s->generation, false);
    s->flags = 0;
  }
}
} // namespace

void pf_init() {
  memset(victim_history, 0, sizeof(victim_history));
  memset(history_head, 0, sizeof(history_head));
  memset(history_count, 0, sizeof(history_count));
  memset(transitions, 0, sizeof(transitions));
  memset(line_states, 0, sizeof(line_states));
  memset(set_degree, 1, sizeof(set_degree));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch,
                int type) {
  (void)ip;
  (void)type;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);

  LineState *state = find_line_state(line);
  if (state != nullptr) {
    if (useful_prefetch && (state->flags & 4) && !(state->flags & 8)) {
      reward_owner(state->owner, state->generation, true);
      state->flags |= 8;
    }
    if (cache_hit) state->flags |= 1;
  }

  if (!cache_hit) train_demand_reuse(set, line);
  predict_from_set(set, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= static_cast<int>(NUM_SETS)) return;
  const uint32_t sidx = static_cast<uint32_t>(set);

  if (evicted_addr != 0) {
    const uint64_t victim_line = evicted_addr >> 6;
    mark_evicted(victim_line);
    train_victim_transition(sidx, victim_line);
    append_victim(sidx, victim_line);
  }

  const uint64_t line = addr >> 6;
  LineState &incoming = get_line_state(line);
  if (prefetch) {
    incoming.flags = static_cast<uint8_t>((incoming.flags & 8) | 1 | 4);
    incoming.flags &= static_cast<uint8_t>(~2);
  } else {
    incoming.flags = 1;
    incoming.owner = 0;
    incoming.generation = 0;
  }
}