#include "pf_api.h"

namespace {
constexpr uint32_t TRANS_SIZE = 512;
constexpr uint32_t GHOST_SIZE = 512;
constexpr uint32_t ISSUED_SIZE = 256;
constexpr uint32_t SET_COUNT = 64;
constexpr uint32_t GHOST_LIFETIME = 4096;

struct TransitionEntry {
  uint64_t source;
  uint64_t target0;
  uint64_t target1;
  uint8_t count0;
  uint8_t count1;
  uint8_t valid;
};

struct GhostEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t set;
  uint8_t valid;
};

struct IssuedEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t valid;
};

struct SetState {
  uint32_t decay_epoch;
  uint32_t last_hit;
  uint8_t turnover;
  uint8_t useful_displaced;
  uint8_t hit_activity;
};

TransitionEntry transitions[TRANS_SIZE];
GhostEntry ghosts[GHOST_SIZE];
IssuedEntry issued[ISSUED_SIZE];
SetState set_state[SET_COUNT];
uint64_t previous_line;
bool have_previous;
uint32_t demand_clock;

uint32_t hash_line(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}

uint32_t transition_index(uint64_t line) {
  return hash_line(line) & (TRANS_SIZE - 1);
}

void train_transition(uint64_t source, uint64_t target) {
  TransitionEntry &e = transitions[transition_index(source)];
  if (!e.valid || e.source != source) {
    e.source = source;
    e.target0 = target;
    e.target1 = 0;
    e.count0 = 1;
    e.count1 = 0;
    e.valid = 1;
    return;
  }

  if (e.target0 == target) {
    if (e.count0 < 15) ++e.count0;
    return;
  }
  if (e.count1 && e.target1 == target) {
    if (e.count1 < 15) ++e.count1;
    return;
  }
  if (e.count1 == 0) {
    e.target1 = target;
    e.count1 = 1;
    return;
  }

  // Misra-Gries-style aging retains frequent successors without an unbounded
  // address-history structure.
  if (e.count0) --e.count0;
  if (e.count1) --e.count1;
  if (e.count0 == 0) {
    e.target0 = target;
    e.count0 = 1;
  } else if (e.count1 == 0) {
    e.target1 = target;
    e.count1 = 1;
  }
}

bool predict_successor(uint64_t source, uint64_t &target) {
  const TransitionEntry &e = transitions[transition_index(source)];
  if (!e.valid || e.source != source) return false;
  if (e.count0 >= e.count1 && e.count0 >= 2) {
    target = e.target0;
    return true;
  }
  if (e.count1 >= 2) {
    target = e.target1;
    return true;
  }
  return false;
}

void decay_set_state(uint32_t set) {
  SetState &s = set_state[set];
  const uint32_t epoch = demand_clock >> 7;
  uint32_t elapsed = epoch - s.decay_epoch;
  if (elapsed) {
    const uint32_t shifts = std::min<uint32_t>(elapsed, 7);
    s.turnover = static_cast<uint8_t>(s.turnover >> shifts);
    s.useful_displaced = static_cast<uint8_t>(s.useful_displaced >> shifts);
    s.hit_activity = static_cast<uint8_t>(s.hit_activity >> shifts);
    s.decay_epoch = epoch;
  }
}

void note_ghost_demand(uint64_t line) {
  GhostEntry &g = ghosts[hash_line(line) & (GHOST_SIZE - 1)];
  if (!g.valid || g.line != line) return;
  if (static_cast<uint32_t>(demand_clock - g.stamp) <= GHOST_LIFETIME) {
    decay_set_state(g.set);
    SetState &s = set_state[g.set];
    if (s.useful_displaced < 31) ++s.useful_displaced;
  }
  g.valid = 0;
}

bool was_recently_issued(uint64_t line) {
  IssuedEntry &e = issued[hash_line(line) & (ISSUED_SIZE - 1)];
  if (!e.valid || e.line != line) return false;
  return static_cast<uint32_t>(demand_clock - e.stamp) < 32;
}

void remember_issue(uint64_t line) {
  IssuedEntry &e = issued[hash_line(line) & (ISSUED_SIZE - 1)];
  e.line = line;
  e.stamp = demand_clock;
  e.valid = 1;
}

int choose_fill_level(uint64_t target_line) {
  const uint32_t set = static_cast<uint32_t>(target_line & (SET_COUNT - 1));
  decay_set_state(set);
  const SetState &s = set_state[set];
  const uint32_t age = s.last_hit ? demand_clock - s.last_hit : 0xffffffffu;

  // Recent hits indicate active demand in the set; turnover and ghost-victim
  // reuse are direct evidence that L1 speculative occupancy is costly.
  const bool recent_demand = age <= 16;
  const bool low_cost = s.turnover <= 3 && s.useful_displaced <= 1 &&
                        s.hit_activity <= 2 && !recent_demand;
  return low_cost ? 1 : 0;
}
} // namespace

void pf_init() {
  memset(transitions, 0, sizeof(transitions));
  memset(ghosts, 0, sizeof(ghosts));
  memset(issued, 0, sizeof(issued));
  memset(set_state, 0, sizeof(set_state));
  previous_line = 0;
  have_previous = false;
  demand_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)useful_prefetch;
  (void)type;
  ++demand_clock;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line & (SET_COUNT - 1));

  note_ghost_demand(line);
  decay_set_state(set);
  if (cache_hit) {
    SetState &s = set_state[set];
    s.last_hit = demand_clock;
    if (s.hit_activity < 31) ++s.hit_activity;
  }

  if (have_previous) train_transition(previous_line, line);

  uint64_t candidate = 0;
  if (predict_successor(line, candidate) && candidate != line &&
      candidate < (uint64_t(1) << 58) && !was_recently_issued(candidate)) {
    const int fill_l1 = choose_fill_level(candidate);
    if (prefetch_line(candidate << 6, fill_l1) != 0)
      remember_issue(candidate);
  }

  previous_line = line;
  have_previous = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)way;
  (void)prefetch;
  const uint32_t target_set = static_cast<uint32_t>(set) & (SET_COUNT - 1);
  decay_set_state(target_set);
  SetState &s = set_state[target_set];
  if (s.turnover < 31) ++s.turnover;

  if (evicted_addr != 0) {
    const uint64_t victim_line = evicted_addr >> 6;
    GhostEntry &g = ghosts[hash_line(victim_line) & (GHOST_SIZE - 1)];
    g.line = victim_line;
    g.stamp = demand_clock;
    g.set = static_cast<uint8_t>((victim_line & (SET_COUNT - 1)));
    g.valid = 1;
  }

  // The address is consumed here to keep the fill interface explicit; set is
  // authoritative for the L1 placement information.
  (void)addr;
}