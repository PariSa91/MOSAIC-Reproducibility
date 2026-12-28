#include "pf_api.h"

namespace {
#define PHASE_MIN_SUPPORT 2

static const int PHASES = 16;
static const int CANDIDATES_PER_PHASE = 8;
static const int PENDING_ENTRIES = 128;
static const int HISTORY = 8;

struct Candidate {
  uint64_t line;
  uint64_t last_observed_visit;
  uint64_t last_issue_visit;
  uint16_t support;
  uint16_t attempts;
  uint16_t useful;
  uint16_t wasted;
  uint16_t lead_sum;
  uint8_t lead_samples;
  int8_t utility;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint64_t issue_load;
  uint8_t phase;
  uint8_t slot;
  bool valid;
  bool filled;
};

Candidate candidates[PHASES][CANDIDATES_PER_PHASE];
Pending pending[PENDING_ENTRIES];
uint8_t miss_history[HISTORY];
uint8_t fill_history[HISTORY];
uint8_t history_pos;
uint8_t history_count;
uint8_t fills_since_load;
uint8_t current_phase;
uint16_t phase_age;
uint64_t phase_visit;
uint64_t demand_loads;
uint64_t accepted_total;
uint64_t completed_total;
uint16_t outstanding;
uint16_t latency_estimate;
bool phase_valid;

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) return i;
  return -1;
}

int free_pending() {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (!pending[i].valid) return i;
  return -1;
}

void adjust_candidate(int phase, int slot, uint64_t line, int delta) {
  if (phase < 0 || phase >= PHASES || slot < 0 || slot >= CANDIDATES_PER_PHASE)
    return;
  Candidate &c = candidates[phase][slot];
  if (!c.valid || c.line != line) return;
  int v = static_cast<int>(c.utility) + delta;
  if (v > 8) v = 8;
  if (v < -8) v = -8;
  c.utility = static_cast<int8_t>(v);
}

int find_candidate(int phase, uint64_t line) {
  for (int i = 0; i < CANDIDATES_PER_PHASE; ++i)
    if (candidates[phase][i].valid && candidates[phase][i].line == line)
      return i;
  return -1;
}

void observe_demand_fill(uint64_t line) {
  if (!phase_valid) return;
  int slot = find_candidate(current_phase, line);
  if (slot < 0) {
    int weakest = 0;
    int weakest_score = 0x7fffffff;
    for (int i = 0; i < CANDIDATES_PER_PHASE; ++i) {
      Candidate &c = candidates[current_phase][i];
      if (!c.valid) {
        weakest = i;
        weakest_score = -1;
        break;
      }
      int score = static_cast<int>(c.support) * 8 +
                  static_cast<int>(c.useful) * 4 -
                  static_cast<int>(c.wasted) * 2 + c.utility;
      if (score < weakest_score) {
        weakest_score = score;
        weakest = i;
      }
    }
    slot = weakest;
    Candidate &c = candidates[current_phase][slot];
    memset(&c, 0, sizeof(c));
    c.line = line;
    c.valid = true;
  }

  Candidate &c = candidates[current_phase][slot];
  if (c.last_observed_visit != phase_visit) {
    if (c.support < 65535) ++c.support;
    unsigned int sum = static_cast<unsigned int>(c.lead_sum) +
                       static_cast<unsigned int>(phase_age);
    if (sum > 65535) sum = 65535;
    c.lead_sum = static_cast<uint16_t>(sum);
    if (c.lead_samples < 255) ++c.lead_samples;
    c.last_observed_visit = phase_visit;
  }
}

int phase_from_history() {
  int misses = 0;
  int fills = 0;
  for (int i = 0; i < history_count; ++i) {
    misses += miss_history[i];
    fills += fill_history[i];
  }
  int miss_bucket = (misses == 0) ? 0 : (misses == 1) ? 1 : (misses <= 3) ? 2 : 3;
  int fill_bucket = (fills == 0) ? 0 : (fills == 1) ? 1 : (fills <= 3) ? 2 : 3;
  return miss_bucket * 4 + fill_bucket;
}

void update_useful_feedback(uint64_t line) {
  int p = find_pending(line);
  if (p < 0) return;
  Pending &q = pending[p];
  Candidate &c = candidates[q.phase][q.slot];
  if (c.valid && c.line == line) {
    if (c.useful < 65535) ++c.useful;
    adjust_candidate(q.phase, q.slot, line, 2);
  }
  q.valid = false;
}
}

void pf_init() {
  memset(candidates, 0, sizeof(candidates));
  memset(pending, 0, sizeof(pending));
  memset(miss_history, 0, sizeof(miss_history));
  memset(fill_history, 0, sizeof(fill_history));
  history_pos = 0;
  history_count = 0;
  fills_since_load = 0;
  current_phase = 0;
  phase_age = 0;
  phase_visit = 0;
  demand_loads = 0;
  accepted_total = 0;
  completed_total = 0;
  outstanding = 0;
  latency_estimate = 2;
  phase_valid = false;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++demand_loads;

  if (useful_prefetch) update_useful_feedback(addr >> 6);

  miss_history[history_pos] = cache_hit ? 0 : 1;
  fill_history[history_pos] = fills_since_load;
  fills_since_load = 0;
  history_pos = static_cast<uint8_t>((history_pos + 1) % HISTORY);
  if (history_count < HISTORY) ++history_count;

  int next_phase = phase_from_history();
  if (!phase_valid || next_phase != current_phase) {
    current_phase = static_cast<uint8_t>(next_phase);
    phase_age = 0;
    ++phase_visit;
    phase_valid = true;
  } else if (phase_age < 65535) {
    ++phase_age;
  }

  Candidate *row = candidates[current_phase];
  int batch_limit = (latency_estimate >= 5) ? 1 : 2;
  if (outstanding >= 4) batch_limit = 1;
  if (outstanding >= 10) batch_limit = 0;

  for (int issued = 0; issued < batch_limit; ++issued) {
    int best = -1;
    int best_score = -0x7fffffff;
    for (int i = 0; i < CANDIDATES_PER_PHASE; ++i) {
      Candidate &c = row[i];
      if (!c.valid || c.support < PHASE_MIN_SUPPORT ||
          c.last_issue_visit == phase_visit)
        continue;
      // Permit two exploratory attempts; thereafter require positive feedback.
      if (c.attempts >= 2 && c.utility <= 0) continue;

      int lead = 0;
      if (c.lead_samples != 0) lead = c.lead_sum / c.lead_samples;
      int due_age = lead - static_cast<int>(latency_estimate);
      if (due_age < 0) due_age = 0;
      if (static_cast<int>(phase_age) < due_age) continue;

      int score = static_cast<int>(c.support) * 16 +
                  static_cast<int>(c.useful) * 8 -
                  static_cast<int>(c.wasted) * 6 +
                  static_cast<int>(c.utility) * 4 -
                  static_cast<int>(lead);
      if (score > best_score) {
        best_score = score;
        best = i;
      }
    }
    if (best < 0) break;

    Candidate &c = row[best];
    int pslot = free_pending();
    if (pslot < 0) break;
    int fill_l1 = (outstanding < 4 && latency_estimate < 5) ? 1 : 0;
    int accepted = prefetch_line(c.line << 6, fill_l1);
    if (accepted == 0) break;

    pending[pslot].line = c.line;
    pending[pslot].issue_load = demand_loads;
    pending[pslot].phase = current_phase;
    pending[pslot].slot = static_cast<uint8_t>(best);
    pending[pslot].valid = true;
    pending[pslot].filled = false;
    c.last_issue_visit = phase_visit;
    if (c.attempts < 65535) ++c.attempts;
    if (outstanding < 65535) ++outstanding;
    ++accepted_total;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  if (fills_since_load < 255) ++fills_since_load;

  if (prefetch) {
    if (outstanding > 0) --outstanding;
    ++completed_total;
    int p = find_pending(line);
    if (p >= 0) {
      Pending &q = pending[p];
      q.filled = true;
      uint64_t elapsed = demand_loads - q.issue_load;
      if (elapsed > 255) elapsed = 255;
      latency_estimate = static_cast<uint16_t>((3 * latency_estimate +
                                                  static_cast<uint16_t>(elapsed) + 2) / 4);
    }
  } else {
    observe_demand_fill(line);
  }

  if (evicted_addr != 0) {
    int p = find_pending(evicted_addr >> 6);
    if (p >= 0 && pending[p].filled) {
      Pending &q = pending[p];
      Candidate &c = candidates[q.phase][q.slot];
      if (c.valid && c.line == q.line) {
        if (c.wasted < 65535) ++c.wasted;
        adjust_candidate(q.phase, q.slot, q.line, -2);
      }
      q.valid = false;
    }
  }
}