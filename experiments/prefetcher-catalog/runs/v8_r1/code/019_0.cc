#include "pf_api.h"

#define OUTCOME_WEIGHT 64

namespace {
static const int SUPPORT_MIN = 3;
static const int CANDIDATES_PER_SET = 6;
static const int PAGE_TRACKERS = 256;
static const int PENDING_ENTRIES = 128;

struct Candidate {
  uint64_t recent_pages[4];
  uint8_t target_offset;
  uint8_t total;
  uint8_t support;
  uint8_t history_count;
  uint8_t history_pos;
  int8_t utility;
  bool valid;
};

struct PageState {
  uint64_t page;
  uint64_t seen_offsets;
  uint64_t issued_offsets;
  uint8_t last_offset;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint8_t source_offset;
  uint8_t candidate_slot;
  bool valid;
  bool filled;
};

Candidate candidates[64][CANDIDATES_PER_SET];
PageState pages[PAGE_TRACKERS];
Pending pending[PENDING_ENTRIES];
uint8_t set_pressure[64];
uint64_t demand_count;
uint32_t pending_cursor;

uint32_t page_index(uint64_t page) {
  uint64_t h = page ^ (page >> 11) ^ (page >> 23);
  return static_cast<uint32_t>(h % PAGE_TRACKERS);
}

int find_candidate(int source, int target) {
  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    if (candidates[source][i].valid &&
        candidates[source][i].target_offset == target)
      return i;
  }
  return -1;
}

void adjust_utility(int source, int slot, int target, int delta) {
  if (source < 0 || source >= 64 || slot < 0 || slot >= CANDIDATES_PER_SET)
    return;
  Candidate &c = candidates[source][slot];
  if (!c.valid || c.target_offset != target) return;
  int value = static_cast<int>(c.utility) + delta;
  if (value > 7) value = 7;
  if (value < -6) value = -6;
  c.utility = static_cast<int8_t>(value);
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) return i;
  return -1;
}

void learn_transition(int source, int target, uint64_t page) {
  if (source == target) return;
  int slot = find_candidate(source, target);
  if (slot < 0) {
    int weakest = 0;
    int weakest_score = 0x7fffffff;
    for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
      Candidate &c = candidates[source][i];
      if (!c.valid) {
        weakest = i;
        weakest_score = -1;
        break;
      }
      int score = static_cast<int>(c.support) * 16 + c.total +
                  static_cast<int>(c.utility) * 2;
      if (score < weakest_score) {
        weakest_score = score;
        weakest = i;
      }
    }
    slot = weakest;
    Candidate &c = candidates[source][slot];
    memset(&c, 0, sizeof(c));
    c.valid = true;
    c.target_offset = static_cast<uint8_t>(target);
    c.utility = 0;
  }

  Candidate &c = candidates[source][slot];
  if (c.total < 255) ++c.total;
  bool already_recent = false;
  for (int i = 0; i < c.history_count; ++i) {
    if (c.recent_pages[i] == page) {
      already_recent = true;
      break;
    }
  }
  if (!already_recent) {
    if (c.support < 255) ++c.support;
    c.recent_pages[c.history_pos] = page;
    c.history_pos = static_cast<uint8_t>((c.history_pos + 1) & 3);
    if (c.history_count < 4) ++c.history_count;
  }
}
}

void pf_init() {
  memset(candidates, 0, sizeof(candidates));
  memset(pages, 0, sizeof(pages));
  memset(pending, 0, sizeof(pending));
  memset(set_pressure, 0, sizeof(set_pressure));
  demand_count = 0;
  pending_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const int offset = static_cast<int>(line & 63);
  const int set = offset;

  ++demand_count;
  if ((demand_count & 63) == 0) {
    for (int s = 0; s < 64; ++s)
      if (set_pressure[s] != 0) --set_pressure[s];
  }
  if (set_pressure[set] < 15) ++set_pressure[set];

  {
    int p = find_pending(line);
    if (p >= 0) {
      if (useful_prefetch) {
        adjust_utility(pending[p].source_offset, pending[p].candidate_slot,
                       static_cast<int>(line & 63), 2);
        pending[p].valid = false;
      } else if (!cache_hit) {
        // The demand missed before this tracked prefetch helped: learn that
        // this transition's issue point or placement was too late.
        adjust_utility(pending[p].source_offset, pending[p].candidate_slot,
                       static_cast<int>(line & 63), -3);
        pending[p].valid = false;
      }
    }
  }

  PageState &state = pages[page_index(page)];
  if (!state.valid || state.page != page) {
    state.page = page;
    state.seen_offsets = 0;
    state.issued_offsets = 0;
    state.last_offset = static_cast<uint8_t>(offset);
    state.valid = true;
  } else {
    if (state.last_offset != offset)
      learn_transition(state.last_offset, offset, page);
    state.last_offset = static_cast<uint8_t>(offset);
  }

  Candidate *row = candidates[set];
  for (int issued = 0; issued < 2; ++issued) {
    int best = -1;
    int best_score = -1;
    for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
      Candidate &c = row[i];
      if (!c.valid || c.support < SUPPORT_MIN || c.total < SUPPORT_MIN ||
          c.utility < 0)
        continue;
      const uint64_t bit = uint64_t(1) << c.target_offset;
      if ((state.seen_offsets & bit) || (state.issued_offsets & bit)) continue;
      int pressure = set_pressure[c.target_offset];
      if (pressure > 11) continue;
      int score = static_cast<int>(c.utility) * OUTCOME_WEIGHT +
                  static_cast<int>(c.support) * 8 +
                  static_cast<int>(c.total) / 8;
      if (score > best_score) {
        best_score = score;
        best = i;
      }
    }
    if (best < 0) break;

    Candidate &c = row[best];
    int destination_pressure = set_pressure[c.target_offset];
    int fill_l1 = (destination_pressure <= 5 && c.support >= SUPPORT_MIN + 1) ? 1 : 0;
    uint64_t target_line = (line & ~uint64_t(63)) | c.target_offset;
    uint64_t target_addr = target_line << 6;
    if (prefetch_line(target_addr, fill_l1) != 0) {
      state.issued_offsets |= uint64_t(1) << c.target_offset;
      int p = find_pending(target_line);
      if (p < 0) {
        p = static_cast<int>(pending_cursor++ % PENDING_ENTRIES);
        pending[p].line = target_line;
        pending[p].source_offset = static_cast<uint8_t>(set);
        pending[p].candidate_slot = static_cast<uint8_t>(best);
        pending[p].valid = true;
        pending[p].filled = false;
      }
    } else {
      state.issued_offsets |= uint64_t(1) << c.target_offset;
    }
  }

  state.seen_offsets |= uint64_t(1) << offset;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  if (prefetch) {
    int p = find_pending(line);
    if (p >= 0) pending[p].filled = true;
  }
  if (evicted_addr != 0) {
    int p = find_pending(evicted_addr >> 6);
    if (p >= 0 && pending[p].filled) {
      adjust_utility(pending[p].source_offset, pending[p].candidate_slot,
                     static_cast<int>(pending[p].line & 63), -2);
      pending[p].valid = false;
    }
  }
}