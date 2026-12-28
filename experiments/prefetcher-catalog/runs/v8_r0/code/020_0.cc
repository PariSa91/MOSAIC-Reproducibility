#include "pf_api.h"

namespace {
// Each phase step covers this many L1D load events; the phase repeats after
// PHASES steps. BASE_LEAD is an adjustable behavior parameter.
static const int PHASE_QUANTUM = 8;
static const int PHASES = 64;
static const int BASE_LEAD = 3;
static const int MAX_LEAD = 12;
static const int MAX_ISSUES_PER_LOAD = 2;
static const int CANDIDATES = 1024;
static const int REQUESTS = 256;

struct Candidate {
  uint64_t line;
  uint32_t age;
  uint8_t phase;
  uint8_t demands;
  uint8_t misses;
  uint8_t valid;
};

// state: 1=pending, 2=filled/resident, 3=demanded while pending,
//        4=filled after that demand (late).
struct Request {
  uint64_t line;
  uint32_t issue_epoch;
  uint32_t fill_epoch;
  uint32_t demand_epoch;
  uint16_t candidate;
  uint8_t state;
  uint8_t valid;
};

Candidate candidates[CANDIDATES];
Request requests[REQUESTS];
uint8_t miss_density[PHASES];
uint32_t load_count;
uint32_t epoch;
uint32_t request_clock;
int lead;
int timing_balance;

uint8_t phase_bucket(uint32_t e) {
  return static_cast<uint8_t>(e % PHASES);
}

uint32_t phase_distance(uint32_t later, uint32_t earlier) {
  return later >= earlier ? later - earlier : 0;
}

int find_candidate(uint8_t phase, uint64_t line) {
  for (int i = 0; i < CANDIDATES; ++i)
    if (candidates[i].valid && candidates[i].phase == phase &&
        candidates[i].line == line)
      return i;
  return -1;
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUESTS; ++i)
    if (requests[i].valid && requests[i].line == line) return i;
  return -1;
}

void tune_lead(int evidence) {
  timing_balance += evidence;
  if (timing_balance >= 6) {
    if (lead < MAX_LEAD) ++lead;
    timing_balance = 0;
  } else if (timing_balance <= -6) {
    if (lead > 1) --lead;
    timing_balance = 0;
  }
}

void train_candidate(uint8_t phase, uint64_t line, bool miss) {
  int idx = find_candidate(phase, line);
  if (idx < 0) {
    int victim = -1;
    for (int i = 0; i < CANDIDATES; ++i) {
      if (!candidates[i].valid) { victim = i; break; }
      if (victim < 0 || candidates[i].age < candidates[victim].age)
        victim = i;
    }
    idx = victim;
    Candidate &c = candidates[idx];
    c.line = line;
    c.phase = phase;
    c.demands = 0;
    c.misses = 0;
    c.valid = 1;
  }
  Candidate &c = candidates[idx];
  c.age = load_count;
  if (c.demands < 15) ++c.demands;
  if (miss && c.misses < 15) ++c.misses;
}

void allocate_request(uint64_t line, uint16_t candidate_index) {
  int slot = -1;
  for (int i = 0; i < REQUESTS; ++i) {
    if (!requests[i].valid) { slot = i; break; }
    if (slot < 0 || requests[i].issue_epoch < requests[slot].issue_epoch)
      slot = i;
  }
  Request &r = requests[slot];
  r.line = line;
  r.issue_epoch = epoch;
  r.fill_epoch = 0;
  r.demand_epoch = 0;
  r.candidate = candidate_index;
  r.state = 1;
  r.valid = 1;
  ++request_clock;
}

void issue_phase_candidates(uint8_t current_phase) {
  if (miss_density[current_phase] < 40) return;

  const uint8_t target_phase = phase_bucket(epoch + static_cast<uint32_t>(lead));
  int issued = 0;
  while (issued < MAX_ISSUES_PER_LOAD) {
    int best = -1;
    int best_score = -1;
    for (int i = 0; i < CANDIDATES; ++i) {
      Candidate &c = candidates[i];
      if (!c.valid || c.phase != target_phase || c.demands < 2 || c.misses < 2)
        continue;
      if (find_request(c.line) >= 0) continue;
      // Require repeated miss evidence, and rank lines with stronger miss
      // recurrence ahead of lines merely seen often.
      int score = 4 * static_cast<int>(c.misses) + c.demands;
      if (score > best_score) { best_score = score; best = i; }
    }
    if (best < 0) break;

    Candidate &c = candidates[best];
    const int fill_l1 = (lead <= 2 && miss_density[current_phase] >= 80) ? 1 : 0;
    if (!prefetch_line(c.line << 6, fill_l1)) break;
    allocate_request(c.line, static_cast<uint16_t>(best));
    ++issued;
  }
}
} // namespace

void pf_init() {
  memset(candidates, 0, sizeof(candidates));
  memset(requests, 0, sizeof(requests));
  memset(miss_density, 0, sizeof(miss_density));
  load_count = 0;
  epoch = 0;
  request_clock = 0;
  lead = BASE_LEAD;
  timing_balance = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_count;
  epoch = load_count / PHASE_QUANTUM;
  const uint8_t phase = phase_bucket(epoch);
  const bool miss = cache_hit == 0;
  const uint8_t sample = miss ? 255 : 0;
  // Decaying per-phase estimate of demand-miss density.
  miss_density[phase] = static_cast<uint8_t>(
      (7 * static_cast<unsigned>(miss_density[phase]) + sample) / 8);

  const uint64_t line = addr >> 6;
  const int req = find_request(line);
  if (req >= 0) {
    Request &r = requests[req];
    if (useful_prefetch && r.state == 2) {
      const uint32_t early = phase_distance(epoch, r.fill_epoch);
      if (early >= 3) tune_lead(-1);
    } else if (miss && r.state == 1) {
      r.state = 3;
      r.demand_epoch = epoch;
    }
  }

  train_candidate(phase, line, miss);
  issue_phase_candidates(phase);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    const int old = find_request(evicted_addr >> 6);
    if (old >= 0) {
      if (requests[old].state == 2) tune_lead(-1);
      requests[old].valid = 0;
    }
  }

  if (!prefetch) return;
  const uint64_t line = addr >> 6;
  const int idx = find_request(line);
  if (idx < 0) return;
  Request &r = requests[idx];
  r.fill_epoch = epoch;
  if (r.state == 3) {
    // The associated demand arrived before the prefetch fill.
    tune_lead(2);
    r.state = 4;
  } else if (r.state == 1) {
    r.state = 2;
  }
}