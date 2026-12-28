#include "pf_api.h"

#define TAIL_REVISIT_PCT 50
#define TAIL_MISS_PCT 30
#define TAIL_WINDOW_LOADS 24

namespace {
constexpr int PAGE_TRACKERS = 256;
constexpr int ACTIVE_RECORDS = 64;
constexpr int PREFETCH_RECORDS = 256;
constexpr int ACTIVITY_CLASSES = 4;
constexpr int MAX_COUNTER = 15;
constexpr int MIN_TRIALS = 4;
constexpr int MIN_INCIDENCE = 3;
constexpr int PREFETCHES_PER_LOAD = 2;

struct TailStats {
  uint8_t trials;
  uint8_t revisited;
  uint8_t miss_revisited;
};

struct PageState {
  uint64_t page;
  uint64_t seen;
  uint64_t issued;
  bool valid;
};

struct ActiveRecord {
  uint64_t line;
  uint8_t remaining;
  uint8_t revisit_count;
  uint8_t activity;
  bool miss_revisit;
  bool valid;
};

struct PrefetchRecord {
  uint64_t line;
  bool used;
  bool valid;
};

TailStats tail_stats[64][ACTIVITY_CLASSES];
uint8_t demand_incidence[64][ACTIVITY_CLASSES];
PageState page_states[PAGE_TRACKERS];
ActiveRecord active[ACTIVE_RECORDS];
PrefetchRecord prefetched[PREFETCH_RECORDS];
bool suppressed[64];
uint32_t active_cursor;
uint32_t prefetch_cursor;

uint32_t page_hash(uint64_t page) {
  uint64_t h = page ^ (page >> 13) ^ (page >> 29) ^ (page >> 41);
  h ^= h >> 17;
  return static_cast<uint32_t>(h) % PAGE_TRACKERS;
}

int popcount64(uint64_t value) {
  int count = 0;
  while (value != 0) {
    value &= value - 1;
    ++count;
  }
  return count;
}

int activity_class(uint64_t seen) {
  const int count = popcount64(seen);
  if (count < 2) return 0;
  if (count < 6) return 1;
  if (count < 16) return 2;
  return 3;
}

void increment_sat(uint8_t &value) {
  if (value < MAX_COUNTER) ++value;
}

int find_prefetch(uint64_t line) {
  for (int i = 0; i < PREFETCH_RECORDS; ++i)
    if (prefetched[i].valid && prefetched[i].line == line) return i;
  return -1;
}

void mark_prefetch_used(uint64_t line) {
  const int slot = find_prefetch(line);
  if (slot >= 0) prefetched[slot].used = true;
}

void remember_prefetch(uint64_t line) {
  int slot = find_prefetch(line);
  if (slot < 0) {
    slot = static_cast<int>(prefetch_cursor++ % PREFETCH_RECORDS);
  }
  prefetched[slot].line = line;
  prefetched[slot].used = false;
  prefetched[slot].valid = true;
}

void finish_observation(const ActiveRecord &record) {
  TailStats &stats = tail_stats[record.line & 63][record.activity];
  increment_sat(stats.trials);
  if (record.revisit_count != 0) increment_sat(stats.revisited);
  if (record.miss_revisit) increment_sat(stats.miss_revisited);
}

void advance_observations(uint64_t line, int cache_hit) {
  for (int i = 0; i < ACTIVE_RECORDS; ++i) {
    ActiveRecord &record = active[i];
    if (!record.valid) continue;

    if (record.line == line) {
      if (record.revisit_count < 3) ++record.revisit_count;
      if (!cache_hit) record.miss_revisit = true;
    }

    if (record.remaining > 0) --record.remaining;
    if (record.remaining == 0) {
      finish_observation(record);
      record.valid = false;
    }
  }
}

void start_observation(uint64_t line, int activity) {
  int slot = -1;
  for (int i = 0; i < ACTIVE_RECORDS; ++i) {
    if (active[i].valid && active[i].line == line) {
      slot = i;
      break;
    }
    if (!active[i].valid && slot < 0) slot = i;
  }
  if (slot < 0) slot = static_cast<int>(active_cursor++ % ACTIVE_RECORDS);

  ActiveRecord &record = active[slot];
  record.line = line;
  record.remaining = TAIL_WINDOW_LOADS;
  record.revisit_count = 0;
  record.activity = static_cast<uint8_t>(activity);
  record.miss_revisit = false;
  record.valid = true;
}

int candidate_score(int offset, int activity) {
  if (suppressed[offset]) return -1;
  const TailStats &stats = tail_stats[offset][activity];
  const uint8_t incidence = demand_incidence[offset][activity];
  if (stats.trials < MIN_TRIALS || incidence < MIN_INCIDENCE) return -1;
  if (static_cast<int>(stats.revisited) * 100 <
      static_cast<int>(stats.trials) * TAIL_REVISIT_PCT)
    return -1;
  if (static_cast<int>(stats.miss_revisited) * 100 <
      static_cast<int>(stats.trials) * TAIL_MISS_PCT)
    return -1;

  // Favor repeated miss-producing tails, while retaining demand-incidence
  // evidence as a tie-breaker among offsets that pass both probability tests.
  return static_cast<int>(stats.miss_revisited) * 32 +
         static_cast<int>(stats.revisited) * 8 + incidence;
}
}

void pf_init() {
  memset(tail_stats, 0, sizeof(tail_stats));
  memset(demand_incidence, 0, sizeof(demand_incidence));
  memset(page_states, 0, sizeof(page_states));
  memset(active, 0, sizeof(active));
  memset(prefetched, 0, sizeof(prefetched));
  memset(suppressed, 0, sizeof(suppressed));
  active_cursor = 0;
  prefetch_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;

  const uint64_t line = addr >> 6;
  const int offset = static_cast<int>(line & 63);
  const uint64_t page = line >> 6;

  if (useful_prefetch) mark_prefetch_used(line);
  advance_observations(line, cache_hit);

  PageState &state = page_states[page_hash(page)];
  if (!state.valid || state.page != page) {
    state.page = page;
    state.seen = 0;
    state.issued = 0;
    state.valid = true;
  }

  const int activity = activity_class(state.seen);
  increment_sat(demand_incidence[offset][activity]);
  // New demand evidence re-enables an offset previously penalized for an
  // unused prefetch eviction.
  suppressed[offset] = false;

  if (useful_prefetch) start_observation(line, activity);

  uint64_t blocked_this_call = 0;
  for (int issued_count = 0; issued_count < PREFETCHES_PER_LOAD; ++issued_count) {
    int best_offset = -1;
    int best_score = -1;
    for (int target = 0; target < 64; ++target) {
      const uint64_t bit = uint64_t(1) << target;
      if ((state.seen & bit) || (state.issued & bit) || (blocked_this_call & bit))
        continue;
      const int score = candidate_score(target, activity);
      if (score > best_score) {
        best_score = score;
        best_offset = target;
      }
    }
    if (best_offset < 0) break;

    const uint64_t target_line = (page << 6) | static_cast<uint64_t>(best_offset);
    const int accepted = prefetch_line(target_line << 6, 1);
    if (accepted != 0) {
      state.issued |= uint64_t(1) << best_offset;
      remember_prefetch(target_line);
    } else {
      blocked_this_call |= uint64_t(1) << best_offset;
      break;
    }
  }

  state.seen |= uint64_t(1) << offset;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int slot = find_prefetch(evicted_addr >> 6);
    if (slot >= 0) {
      if (!prefetched[slot].used)
        suppressed[(evicted_addr >> 6) & 63] = true;
      prefetched[slot].valid = false;
    }
  }

  if (prefetch) remember_prefetch(addr >> 6);
}