#include "pf_api.h"

namespace {
#define ADMIT_SUPPORT 3

constexpr uint32_t CANDIDATE_COUNT = 512;
constexpr uint32_t TRACKER_COUNT = 1024;
constexpr uint32_t CHURN_LIMIT = 4;
constexpr uint32_t DAMAGE_LIMIT = 3;
constexpr uint32_t MAX_CANDIDATE_AGE = 4096;

struct Candidate {
  uint64_t trigger;
  uint64_t target;
  uint32_t last_event;
  uint8_t support;
  uint8_t valid;
};

struct LineState {
  uint64_t tag;
  uint8_t valid;
  uint8_t resident;
  uint8_t pending;
  uint8_t unused_prefetch;
};

Candidate candidates[CANDIDATE_COUNT];
LineState line_states[TRACKER_COUNT];
uint8_t set_churn[64];
uint8_t set_damage[64];
uint64_t previous_line;
bool have_previous;
uint32_t load_event;
uint32_t decay_clock;
uint32_t damage_decay_clock;
uint32_t tracker_replace;

uint32_t hash_line(uint64_t line, uint32_t mask) {
  line ^= line >> 17;
  line *= 0xed5ad4bbU;
  line ^= line >> 11;
  return static_cast<uint32_t>(line) & mask;
}

LineState* find_line_state(uint64_t line, bool create) {
  const uint32_t index = hash_line(line, TRACKER_COUNT - 1);
  LineState& state = line_states[index];
  if (state.valid && state.tag == line)
    return &state;
  if (!create)
    return nullptr;

  // Direct-mapped metadata keeps lookup bounded; replacement only loses
  // bookkeeping, never a learned transition or a cache line.
  state.tag = line;
  state.valid = 1;
  state.resident = 0;
  state.pending = 0;
  state.unused_prefetch = 0;
  return &state;
}

void age_feedback() {
  if (++decay_clock >= 64) {
    decay_clock = 0;
    for (uint32_t i = 0; i < 64; ++i)
      if (set_churn[i] != 0)
        --set_churn[i];
  }
  if (++damage_decay_clock >= 256) {
    damage_decay_clock = 0;
    for (uint32_t i = 0; i < 64; ++i)
      if (set_damage[i] != 0)
        --set_damage[i];
  }
}

void train_transition(uint64_t trigger, uint64_t target) {
  const uint32_t index = hash_line(trigger, CANDIDATE_COUNT - 1);
  Candidate& c = candidates[index];
  if (!c.valid || c.trigger != trigger) {
    c.trigger = trigger;
    c.target = target;
    c.last_event = load_event;
    c.support = 1;
    c.valid = 1;
    return;
  }

  if (c.target == target) {
    if (c.support < 15)
      ++c.support;
  } else if (c.support <= 1) {
    c.target = target;
    c.support = 1;
  } else {
    --c.support;
  }
  c.last_event = load_event;
}

void record_demand(uint64_t line, int useful_prefetch) {
  LineState* state = find_line_state(line, true);
  if (useful_prefetch) {
    const uint32_t set = static_cast<uint32_t>(line & 63U);
    if (set_damage[set] != 0)
      --set_damage[set];
    if (state->unused_prefetch)
      state->unused_prefetch = 0;
  }
}
} // namespace

void pf_init() {
  memset(candidates, 0, sizeof(candidates));
  memset(line_states, 0, sizeof(line_states));
  memset(set_churn, 0, sizeof(set_churn));
  memset(set_damage, 0, sizeof(set_damage));
  previous_line = 0;
  have_previous = false;
  load_event = 0;
  decay_clock = 0;
  damage_decay_clock = 0;
  tracker_replace = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  ++load_event;
  age_feedback();
  record_demand(line, useful_prefetch);

  // A repeated transition from this demand line is the sole candidate source.
  const uint32_t index = hash_line(line, CANDIDATE_COUNT - 1);
  Candidate& c = candidates[index];
  if (c.valid && c.trigger == line && c.target != line &&
      c.support >= ADMIT_SUPPORT &&
      static_cast<uint32_t>(load_event - c.last_event) <= MAX_CANDIDATE_AGE) {
    const uint64_t target = c.target;
    const uint32_t target_set = static_cast<uint32_t>(target & 63U);
    LineState* state = find_line_state(target, false);
    const bool already_tracked = state && (state->resident || state->pending);
    if (!already_tracked && set_churn[target_set] <= CHURN_LIMIT &&
        set_damage[target_set] <= DAMAGE_LIMIT) {
      if (prefetch_line(target << 6, 1) != 0) {
        state = find_line_state(target, true);
        state->pending = 1;
      }
    }
  }

  if (have_previous && previous_line != line)
    train_transition(previous_line, line);
  previous_line = line;
  have_previous = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  const uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    LineState* old_state = find_line_state(evicted_line, false);
    if (old_state) {
      if (old_state->unused_prefetch) {
        const uint32_t old_set = static_cast<uint32_t>(evicted_line & 63U);
        if (set_damage[old_set] < 7)
          ++set_damage[old_set];
      }
      old_state->resident = 0;
      old_state->pending = 0;
      old_state->unused_prefetch = 0;
    }
  }

  if (set >= 0 && set < 64 && set_churn[set] < 15)
    ++set_churn[set];

  LineState* state = find_line_state(line, true);
  state->resident = 1;
  state->pending = 0;
  state->unused_prefetch = prefetch ? 1 : 0;
  tracker_replace = (tracker_replace + 1) & (TRACKER_COUNT - 1);
  (void)tracker_replace;
}