#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t NUM_CONTEXTS = 32;
constexpr uint32_t TARGETS_PER_CONTEXT = 8;
constexpr uint32_t EVICTION_SLOTS = 512;
constexpr uint64_t EVICTION_MAX_AGE = 2048;
constexpr uint32_t HIT_RUN_TRIGGER = 8;
constexpr uint8_t BURST_MISSES = 4;

struct Target {
  uint64_t line;
  uint64_t last_train;
  uint8_t confidence;
  uint8_t confirmations;
  uint8_t promoted;
  uint8_t resident;
  uint8_t pending;
  uint8_t valid;
};

struct EvictedLine {
  uint64_t line;
  uint64_t stamp;
  uint8_t valid;
};

struct SetRun {
  uint8_t hits;
  uint8_t misses;
};

Target targets[NUM_CONTEXTS][TARGETS_PER_CONTEXT];
EvictedLine evicted[EVICTION_SLOTS];
SetRun set_runs[NUM_SETS];
uint64_t demand_clock;
uint32_t global_hit_run;
bool episode_active;
uint8_t episode_context;
uint8_t episode_misses_left;

uint32_t line_set(uint64_t line) {
  return static_cast<uint32_t>(line) & (NUM_SETS - 1);
}

uint32_t global_hit_bin(uint32_t run) {
  if (run < 16) return 0;
  if (run < 32) return 1;
  if (run < 64) return 2;
  return 3;
}

uint32_t local_hit_bin(uint8_t run) {
  if (run < 2) return 0;
  if (run < 6) return 1;
  if (run < 16) return 2;
  return 3;
}

uint8_t make_context(uint32_t prior_global_hits, const SetRun &run) {
  const uint32_t global_bin = global_hit_bin(prior_global_hits);
  const uint32_t local_bin = local_hit_bin(run.hits);
  const uint32_t miss_bin = run.misses >= 2 ? 1 : 0;
  return static_cast<uint8_t>(global_bin * 8 + local_bin * 2 + miss_bin);
}

Target *find_target(uint8_t context, uint64_t line) {
  for (uint32_t i = 0; i < TARGETS_PER_CONTEXT; ++i) {
    Target &t = targets[context][i];
    if (t.valid && t.line == line) return &t;
  }
  return nullptr;
}

Target &learn_target(uint8_t context, uint64_t line) {
  Target *victim = nullptr;
  for (uint32_t i = 0; i < TARGETS_PER_CONTEXT; ++i) {
    Target &t = targets[context][i];
    if (t.valid && t.line == line) {
      if (t.confidence < 7) ++t.confidence;
      t.last_train = demand_clock;
      return t;
    }
    if (!t.valid) {
      victim = &t;
      break;
    }
    if (t.pending) continue;
    if (victim == nullptr || t.confidence < victim->confidence ||
        (t.confidence == victim->confidence && t.last_train < victim->last_train))
      victim = &t;
  }
  if (victim == nullptr) victim = &targets[context][0];
  memset(victim, 0, sizeof(*victim));
  victim->valid = 1;
  victim->line = line;
  victim->last_train = demand_clock;
  victim->confidence = 1;
  return *victim;
}

bool was_recently_evicted(uint64_t line) {
  const uint32_t slot = static_cast<uint32_t>((line ^ (line >> 11) ^ (line >> 23)) &
                                             (EVICTION_SLOTS - 1));
  const EvictedLine &e = evicted[slot];
  return e.valid && e.line == line && demand_clock - e.stamp <= EVICTION_MAX_AGE;
}

void remember_eviction(uint64_t line) {
  const uint32_t slot = static_cast<uint32_t>((line ^ (line >> 11) ^ (line >> 23)) &
                                             (EVICTION_SLOTS - 1));
  evicted[slot].line = line;
  evicted[slot].stamp = demand_clock;
  evicted[slot].valid = 1;
}

void finish_episode() {
  if (!episode_active) return;
  for (uint32_t i = 0; i < TARGETS_PER_CONTEXT; ++i) {
    Target &t = targets[episode_context][i];
    if (t.valid && t.pending) {
      t.pending = 0;
      if (t.confidence > 0) --t.confidence;
      if (t.confidence < 2) t.promoted = 0;
    }
  }
  episode_active = false;
  episode_misses_left = 0;
}

void confirm_target(uint64_t line) {
  if (!episode_active) return;
  Target *t = find_target(episode_context, line);
  if (t == nullptr || !t->pending) return;
  t->pending = 0;
  if (t->confirmations < 7) ++t->confirmations;
  if (t->confirmations >= 2) t->promoted = 1;
  if (t->confidence < 7) ++t->confidence;
  t->last_train = demand_clock;
}

void learn_from_demand(uint64_t line) {
  if (!episode_active || !was_recently_evicted(line)) return;
  Target &t = learn_target(episode_context, line);
  t.last_train = demand_clock;
}

void stage_targets(uint64_t current_line) {
  uint32_t issued = 0;
  for (uint32_t attempt = 0; attempt < 2; ++attempt) {
    Target *best = nullptr;
    for (uint32_t i = 0; i < TARGETS_PER_CONTEXT; ++i) {
      Target &t = targets[episode_context][i];
      if (!t.valid || t.confidence < 2 || t.pending || t.resident ||
          t.line == current_line)
        continue;
      if (best == nullptr || t.confidence > best->confidence ||
          (t.confidence == best->confidence && t.last_train > best->last_train))
        best = &t;
    }
    if (best == nullptr) break;
    const int fill_l1 = best->promoted ? 1 : 0;
    if (prefetch_line(best->line << 6, fill_l1) == 0) break;
    best->pending = 1;
    ++issued;
  }
  (void)issued;
}
} // namespace

void pf_init() {
  memset(targets, 0, sizeof(targets));
  memset(evicted, 0, sizeof(evicted));
  memset(set_runs, 0, sizeof(set_runs));
  demand_clock = 0;
  global_hit_run = 0;
  episode_active = false;
  episode_context = 0;
  episode_misses_left = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)useful_prefetch;
  (void)type;
  ++demand_clock;
  const uint64_t line = addr >> 6;
  const uint32_t set = line_set(line);
  const bool hit = cache_hit != 0;
  const bool boundary = !episode_active && !hit && global_hit_run >= HIT_RUN_TRIGGER;
  const uint32_t prior_global_hits = global_hit_run;
  const SetRun prior_set_run = set_runs[set];

  if (episode_active) {
    confirm_target(line);
    if (!hit) learn_from_demand(line);
    if (hit) {
      finish_episode();
    } else {
      if (episode_misses_left > 0) --episode_misses_left;
      if (episode_misses_left == 0) finish_episode();
    }
  }

  if (boundary) {
    episode_context = make_context(prior_global_hits, prior_set_run);
    episode_active = true;
    episode_misses_left = BURST_MISSES;
    learn_from_demand(line);
    stage_targets(line);
    if (episode_misses_left > 0) --episode_misses_left;
  }

  if (hit) {
    global_hit_run = std::min<uint32_t>(global_hit_run + 1, 65535);
    if (set_runs[set].hits < 255) ++set_runs[set].hits;
    set_runs[set].misses = 0;
  } else {
    global_hit_run = 0;
    set_runs[set].hits = 0;
    if (set_runs[set].misses < 255) ++set_runs[set].misses;
  }

  if (boundary && episode_active && episode_misses_left == 0) finish_episode();
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) {
    const uint64_t victim_line = evicted_addr >> 6;
    remember_eviction(victim_line);
    for (uint32_t c = 0; c < NUM_CONTEXTS; ++c) {
      Target *t = find_target(static_cast<uint8_t>(c), victim_line);
      if (t != nullptr) t->resident = 0;
    }
  }
  const uint64_t incoming_line = addr >> 6;
  for (uint32_t c = 0; c < NUM_CONTEXTS; ++c) {
    Target *t = find_target(static_cast<uint8_t>(c), incoming_line);
    if (t != nullptr) t->resident = 1;
  }
}