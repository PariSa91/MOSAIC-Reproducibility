#include "pf_api.h"

namespace {
#define OBS_WINDOW 12
#define SCORE_THRESHOLD 4

static const int PAGE_TRACKERS = 512;
static const int TARGETS_PER_SOURCE = 8;
static const int PENDING_ENTRIES = 256;

struct Candidate {
  uint8_t target;
  uint8_t support;
  int8_t utility;
  bool valid;
};

struct PageState {
  uint64_t page;
  uint64_t seen;
  uint64_t issued;
  uint8_t last_offset;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint8_t source;
  uint8_t target;
  uint8_t slot;
  bool valid;
  bool used;
  bool repeated;
};

struct Observation {
  uint64_t line;
  uint8_t remaining;
  bool active;
};

Candidate candidates[64][TARGETS_PER_SOURCE];
PageState pages[PAGE_TRACKERS];
Pending pending[PENDING_ENTRIES];
Observation observations[64];
uint8_t set_score[64];
uint32_t pending_cursor;

uint32_t page_index(uint64_t page) {
  uint64_t h = page ^ (page >> 13) ^ (page >> 29);
  return static_cast<uint32_t>(h % PAGE_TRACKERS);
}

int find_candidate(int source, int target) {
  for (int i = 0; i < TARGETS_PER_SOURCE; ++i) {
    const Candidate &c = candidates[source][i];
    if (c.valid && c.target == target) return i;
  }
  return -1;
}

void adjust_candidate(int source, int slot, int target, int delta) {
  if (source < 0 || source >= 64 || slot < 0 || slot >= TARGETS_PER_SOURCE)
    return;
  Candidate &c = candidates[source][slot];
  if (!c.valid || c.target != target) return;
  int value = static_cast<int>(c.utility) + delta;
  if (value > 7) value = 7;
  if (value < -7) value = -7;
  c.utility = static_cast<int8_t>(value);
}

void adjust_set(int set, int delta) {
  if (set < 0 || set >= 64) return;
  int value = static_cast<int>(set_score[set]) + delta;
  if (value > 15) value = 15;
  if (value < 0) value = 0;
  set_score[set] = static_cast<uint8_t>(value);
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) return i;
  return -1;
}

void learn_transition(int source, int target) {
  if (source == target) return;
  int slot = find_candidate(source, target);
  if (slot < 0) {
    int weakest = 0;
    int weakest_score = 0x7fffffff;
    for (int i = 0; i < TARGETS_PER_SOURCE; ++i) {
      Candidate &c = candidates[source][i];
      if (!c.valid) {
        weakest = i;
        weakest_score = -1;
        break;
      }
      int score = static_cast<int>(c.support) * 4 + c.utility;
      if (score < weakest_score) {
        weakest_score = score;
        weakest = i;
      }
    }
    slot = weakest;
    Candidate &c = candidates[source][slot];
    c.target = static_cast<uint8_t>(target);
    c.support = 0;
    c.utility = 0;
    c.valid = true;
  }
  Candidate &c = candidates[source][slot];
  if (c.support < 255) ++c.support;
}

void close_observation_if_matching(uint64_t line) {
  int set = static_cast<int>(line & 63);
  if (observations[set].active && observations[set].line == line)
    observations[set].active = false;
}
}

void pf_init() {
  memset(candidates, 0, sizeof(candidates));
  memset(pages, 0, sizeof(pages));
  memset(pending, 0, sizeof(pending));
  memset(observations, 0, sizeof(observations));
  for (int s = 0; s < 64; ++s) set_score[s] = 5;
  pending_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const int offset = static_cast<int>(line & 63);
  const int set = offset;

  // A repeat access and demand misses provide continuation evidence during
  // the observation window opened by a prefetched line's first use.
  for (int s = 0; s < 64; ++s) {
    Observation &o = observations[s];
    if (!o.active) continue;
    if (o.line == line) {
      int p = find_pending(line);
      if (p >= 0 && pending[p].used && !pending[p].repeated) {
        pending[p].repeated = true;
        adjust_candidate(pending[p].source, pending[p].slot,
                         pending[p].target, 2);
        adjust_set(s, 2);
      }
      o.active = false;
      continue;
    }
    if (s == set && !cache_hit) adjust_set(s, 1);
    if (s == set && o.remaining > 0) {
      --o.remaining;
      if (o.remaining == 0) o.active = false;
    }
  }

  if (useful_prefetch) {
    int p = find_pending(line);
    if (p >= 0 && !pending[p].used) {
      pending[p].used = true;
      adjust_candidate(pending[p].source, pending[p].slot,
                       pending[p].target, 1);
      adjust_set(set, -1);
      observations[set].line = line;
      observations[set].remaining = OBS_WINDOW;
      observations[set].active = true;
    }
  }

  PageState &state = pages[page_index(page)];
  if (!state.valid || state.page != page) {
    state.page = page;
    state.seen = 0;
    state.issued = 0;
    state.last_offset = static_cast<uint8_t>(offset);
    state.valid = true;
  } else {
    if (state.last_offset != offset)
      learn_transition(state.last_offset, offset);
    state.last_offset = static_cast<uint8_t>(offset);
  }

  // One evidence-ranked, not-yet-touched spatial companion at most per load.
  if (set_score[set] >= SCORE_THRESHOLD) {
    int best = -1;
    int best_score = -0x7fffffff;
    for (int i = 0; i < TARGETS_PER_SOURCE; ++i) {
      const Candidate &c = candidates[set][i];
      if (!c.valid || c.support < 2 || c.utility < -2) continue;
      const uint64_t bit = uint64_t(1) << c.target;
      if ((state.seen & bit) || (state.issued & bit)) continue;
      int score = static_cast<int>(c.support) * 4 + c.utility;
      if (score > best_score) {
        best_score = score;
        best = i;
      }
    }
    if (best >= 0) {
      Candidate &c = candidates[set][best];
      const uint64_t target_line = (line & ~uint64_t(63)) | c.target;
      if (prefetch_line(target_line << 6, 1) != 0) {
        state.issued |= uint64_t(1) << c.target;
        int p = find_pending(target_line);
        if (p < 0) {
          p = static_cast<int>(pending_cursor++ % PENDING_ENTRIES);
          pending[p].line = target_line;
          pending[p].source = static_cast<uint8_t>(set);
          pending[p].target = c.target;
          pending[p].slot = static_cast<uint8_t>(best);
          pending[p].valid = true;
          pending[p].used = false;
          pending[p].repeated = false;
        }
      } else {
        state.issued |= uint64_t(1) << c.target;
      }
    }
  }
  state.seen |= uint64_t(1) << offset;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  if (prefetch) {
    // The pending record is installed when the request is accepted; no fill
    // action is needed here beyond retaining that association for feedback.
    (void)find_pending(line);
  }
  if (evicted_addr != 0) {
    const uint64_t victim = evicted_addr >> 6;
    int p = find_pending(victim);
    if (p >= 0) {
      if (!pending[p].used || !pending[p].repeated) {
        adjust_candidate(pending[p].source, pending[p].slot,
                         pending[p].target, -2);
        adjust_set(pending[p].source, -1);
      }
      close_observation_if_matching(victim);
      pending[p].valid = false;
    }
  }
}