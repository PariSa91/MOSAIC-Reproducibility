#include "pf_api.h"

namespace {
#define GHOST_LIFETIME 128
#define PREFETCH_LEAD 8

static const int SETS = 64;
static const int STACK_SIZE = 12;
static const int GHOSTS_PER_SET = 32;
static const int PENDING_SIZE = 1024;
static const int DEPTH_CLASSES = 4;
static const int ACTIVITY_CLASSES = 4;
static const int COHORTS = DEPTH_CLASSES * ACTIVITY_CLASSES;
static const int DISTANCE_BINS = 8;

struct Ghost {
  uint64_t line;
  uint64_t turnover;
  uint8_t depth_class;
  uint8_t activity_class;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint8_t cohort;
  bool valid;
  bool filled;
};

struct Cohort {
  uint16_t returns;
  uint16_t nonreturns;
  uint16_t histogram[DISTANCE_BINS];
  uint16_t attempts;
  uint16_t useful;
  uint16_t bad;
};

uint64_t recency[SETS][STACK_SIZE];
uint8_t recency_count[SETS];
uint64_t turnover[SETS];
uint8_t activity[SETS];
Ghost ghosts[SETS][GHOSTS_PER_SET];
uint8_t ghost_cursor[SETS];
Pending pending[PENDING_SIZE];
Cohort cohorts[COHORTS];
uint64_t demand_clock;

uint32_t pending_index(uint64_t line) {
  uint64_t h = line ^ (line >> 17) ^ (line >> 31);
  h *= 0x9e3779b97f4a7c15ULL;
  return static_cast<uint32_t>((h >> 54) & (PENDING_SIZE - 1));
}

int depth_class_for(uint64_t line, int set) {
  for (int i = 0; i < recency_count[set]; ++i) {
    if (recency[set][i] == line) {
      if (i <= 2) return 0;
      if (i <= 5) return 1;
      return 2;
    }
  }
  return 3;
}

int activity_class_for(int set) {
  if (activity[set] < 3) return 0;
  if (activity[set] < 7) return 1;
  if (activity[set] < 13) return 2;
  return 3;
}

int cohort_index(int depth, int act) {
  if (depth < 0) depth = 0;
  if (depth >= DEPTH_CLASSES) depth = DEPTH_CLASSES - 1;
  if (act < 0) act = 0;
  if (act >= ACTIVITY_CLASSES) act = ACTIVITY_CLASSES - 1;
  return depth * ACTIVITY_CLASSES + act;
}

int distance_bin(uint64_t distance) {
  if (distance <= 2) return 0;
  if (distance <= 4) return 1;
  if (distance <= 8) return 2;
  if (distance <= 16) return 3;
  if (distance <= 32) return 4;
  if (distance <= 64) return 5;
  if (distance <= 128) return 6;
  return 7;
}

int distance_center(int bin) {
  static const int centers[DISTANCE_BINS] = {2, 4, 6, 12, 24, 48, 96, 144};
  return centers[bin];
}

int find_ghost(uint64_t line, int set) {
  for (int i = 0; i < GHOSTS_PER_SET; ++i)
    if (ghosts[set][i].valid && ghosts[set][i].line == line) return i;
  return -1;
}

int find_pending(uint64_t line) {
  const uint32_t i = pending_index(line);
  if (pending[i].valid && pending[i].line == line) return static_cast<int>(i);
  return -1;
}

void add_nonreturn(const Ghost &g) {
  if (!g.valid) return;
  Cohort &c = cohorts[cohort_index(g.depth_class, g.activity_class)];
  if (c.nonreturns < 65500) ++c.nonreturns;
}

void expire_ghosts(int set) {
  for (int i = 0; i < GHOSTS_PER_SET; ++i) {
    Ghost &g = ghosts[set][i];
    if (g.valid && turnover[set] >= g.turnover &&
        turnover[set] - g.turnover > GHOST_LIFETIME) {
      add_nonreturn(g);
      g.valid = false;
    }
  }
}

void update_recency(uint64_t line, int set) {
  int found = -1;
  for (int i = 0; i < recency_count[set]; ++i) {
    if (recency[set][i] == line) {
      found = i;
      break;
    }
  }
  if (found < 0) {
    if (turnover[set] != UINT64_MAX) ++turnover[set];
    if (activity[set] < 31) ++activity[set];
  }
  int old_count = recency_count[set];
  int new_count = old_count;
  if (found < 0 && new_count < STACK_SIZE) ++new_count;
  int start = found >= 0 ? found : (old_count < STACK_SIZE ? old_count : STACK_SIZE - 1);
  for (int i = start; i > 0; --i) recency[set][i] = recency[set][i - 1];
  recency[set][0] = line;
  recency_count[set] = static_cast<uint8_t>(new_count);
}

void record_return(const Ghost &g, uint64_t distance) {
  Cohort &c = cohorts[cohort_index(g.depth_class, g.activity_class)];
  if (c.returns < 65500) ++c.returns;
  int b = distance_bin(distance);
  if (c.histogram[b] < 65500) ++c.histogram[b];
}

bool cohort_allowed(const Cohort &c) {
  const unsigned total = static_cast<unsigned>(c.returns) + c.nonreturns;
  if (c.returns < 3 || total < 5) return false;
  if (static_cast<unsigned>(c.returns) * 100 < total * 40) return false;
  // Delayed feedback gates cohorts that have repeatedly issued requests
  // without producing a timely, useful demand hit.
  if (c.attempts >= 5 && static_cast<unsigned>(c.useful) * 2 < c.bad) return false;
  return true;
}

void learn_pending_result(uint64_t line, bool useful) {
  int p = find_pending(line);
  if (p < 0) return;
  Pending &q = pending[p];
  Cohort &c = cohorts[q.cohort];
  if (useful) {
    if (c.useful < 65500) ++c.useful;
  } else {
    if (c.bad < 65500) ++c.bad;
  }
  q.valid = false;
}

void consider_prefetch(int set) {
  int best_ghost = -1;
  int best_cohort = -1;
  int best_score = -1;

  for (int i = 0; i < GHOSTS_PER_SET; ++i) {
    Ghost &g = ghosts[set][i];
    if (!g.valid || turnover[set] < g.turnover) continue;
    uint64_t elapsed = turnover[set] - g.turnover;
    if (elapsed > GHOST_LIFETIME) continue;

    int ci = cohort_index(g.depth_class, g.activity_class);
    Cohort &c = cohorts[ci];
    if (!cohort_allowed(c)) continue;

    int selected_bin = -1;
    int selected_count = 0;
    for (int b = 0; b < DISTANCE_BINS; ++b) {
      int count = c.histogram[b];
      if (count > selected_count) {
        selected_count = count;
        selected_bin = b;
      }
    }
    if (selected_bin < 0 || selected_count < 2) continue;
    if (static_cast<unsigned>(selected_count) * 100 <
        static_cast<unsigned>(c.returns) * 30) continue;

    int center = distance_center(selected_bin);
    int trigger = center - PREFETCH_LEAD;
    if (trigger < 0) trigger = 0;
    // Trigger once the learned return window is close enough to allow lead
    // time, but do not continue issuing after the predicted return is stale.
    if (elapsed + 1 < static_cast<uint64_t>(trigger) ||
        elapsed > static_cast<uint64_t>(center + 2)) continue;
    if (find_pending(g.line) >= 0) continue;

    int score = selected_count * 16 + c.returns * 2 - c.nonreturns;
    if (score > best_score) {
      best_score = score;
      best_ghost = i;
      best_cohort = ci;
    }
  }

  if (best_ghost < 0) return;
  Ghost &g = ghosts[set][best_ghost];
  const int dest_set = static_cast<int>(g.line & 63);
  Cohort &c = cohorts[best_cohort];
  const bool low_pressure = activity[dest_set] < 7;
  const bool strong = c.returns >= 6 &&
      static_cast<unsigned>(c.returns) * 100 >=
      (static_cast<unsigned>(c.returns) + c.nonreturns) * 60;
  int fill_l1 = (low_pressure && strong) ? 1 : 0;

  if (prefetch_line(g.line << 6, fill_l1) != 0) {
    const uint32_t p = pending_index(g.line);
    pending[p].line = g.line;
    pending[p].cohort = static_cast<uint8_t>(best_cohort);
    pending[p].valid = true;
    pending[p].filled = false;
    if (c.attempts < 65500) ++c.attempts;
    // A ghost candidate is attempted at most once during this eviction epoch.
    g.valid = false;
  }
}
}

void pf_init() {
  memset(recency, 0, sizeof(recency));
  memset(recency_count, 0, sizeof(recency_count));
  memset(turnover, 0, sizeof(turnover));
  memset(activity, 0, sizeof(activity));
  memset(ghosts, 0, sizeof(ghosts));
  memset(ghost_cursor, 0, sizeof(ghost_cursor));
  memset(pending, 0, sizeof(pending));
  memset(cohorts, 0, sizeof(cohorts));
  demand_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & 63);

  ++demand_clock;
  if ((demand_clock & 255) == 0) {
    for (int s = 0; s < SETS; ++s)
      if (activity[s] != 0) --activity[s];
  }

  const int gi = find_ghost(line, set);
  if (gi >= 0) {
    Ghost g = ghosts[set][gi];
    uint64_t distance = turnover[set] >= g.turnover ? turnover[set] - g.turnover : 0;
    record_return(g, distance);
    ghosts[set][gi].valid = false;
  }
  if (useful_prefetch) learn_pending_result(line, true);

  update_recency(line, set);
  expire_ghosts(set);
  consider_prefetch(set);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= 64) set = static_cast<int>(line & 63);

  if (prefetch) {
    int p = find_pending(line);
    if (p >= 0) pending[p].filled = true;
  }

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int evicted_set = set;
    int p = find_pending(evicted_line);
    if (p >= 0 && pending[p].filled) {
      Cohort &c = cohorts[pending[p].cohort];
      if (c.bad < 65500) ++c.bad;
      pending[p].valid = false;
    }

    int old = find_ghost(evicted_line, evicted_set);
    if (old >= 0) ghosts[evicted_set][old].valid = false;
    int depth = depth_class_for(evicted_line, evicted_set);
    int act = activity_class_for(evicted_set);
    int slot = ghost_cursor[evicted_set]++ % GHOSTS_PER_SET;
    if (ghosts[evicted_set][slot].valid) add_nonreturn(ghosts[evicted_set][slot]);
    Ghost &g = ghosts[evicted_set][slot];
    g.line = evicted_line;
    g.turnover = turnover[evicted_set];
    g.depth_class = static_cast<uint8_t>(depth);
    g.activity_class = static_cast<uint8_t>(act);
    g.valid = true;
  }
}