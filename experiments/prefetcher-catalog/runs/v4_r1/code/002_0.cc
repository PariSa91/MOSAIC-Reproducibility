#include "pf_api.h"

#define CYCLE_HORIZON 48

namespace {
constexpr int NUM_SETS = 64;
constexpr int CANDIDATES_PER_SET = 8;
constexpr int EVICTION_WINDOW = 32;
constexpr int EVICTION_HISTORY = 8;
constexpr int SIGNATURE_HISTORY = 4;
constexpr int MIN_CONFIDENCE = 2;

struct Candidate {
  uint64_t line;
  uint64_t eviction_tick;
  uint64_t last_event;
  uint8_t signature;
  uint8_t pressure;
  uint8_t confidence;
  bool valid;
  bool awaiting_reuse;
  bool issued;
};

struct SetState {
  uint64_t demand_tick;
  uint64_t eviction_ticks[EVICTION_HISTORY];
  uint8_t eviction_valid[EVICTION_HISTORY];
  uint8_t eviction_pos;
  uint8_t eviction_count;
  uint8_t signature_hashes[SIGNATURE_HISTORY];
  uint8_t signature_valid[SIGNATURE_HISTORY];
  uint8_t signature_pos;
  uint8_t signature_count;
  Candidate candidates[CANDIDATES_PER_SET];
};

SetState sets[NUM_SETS];

uint8_t current_signature(const SetState &s) {
  uint8_t result = 0;
  for (int i = 0; i < SIGNATURE_HISTORY; ++i) {
    if (s.signature_valid[i])
      result ^= s.signature_hashes[i];
  }
  return result;
}

uint8_t pressure_bucket(const SetState &s) {
  int count = 0;
  for (int i = 0; i < EVICTION_HISTORY; ++i) {
    if (s.eviction_valid[i] && s.demand_tick >= s.eviction_ticks[i] &&
        s.demand_tick - s.eviction_ticks[i] <= EVICTION_WINDOW)
      ++count;
  }
  return static_cast<uint8_t>(count > 3 ? 3 : count);
}

int bit_distance(uint8_t a, uint8_t b) {
  uint8_t x = static_cast<uint8_t>(a ^ b);
  int count = 0;
  while (x) {
    count += x & 1;
    x >>= 1;
  }
  return count;
}

uint8_t line_fingerprint(uint64_t line) {
  line ^= line >> 17;
  line *= 0x9e3779b97f4a7c15ULL;
  line ^= line >> 23;
  return static_cast<uint8_t>(line ^ (line >> 8) ^ (line >> 16));
}

Candidate *find_candidate(SetState &s, uint64_t line) {
  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    Candidate &c = s.candidates[i];
    if (c.valid && c.line == line)
      return &c;
  }
  return nullptr;
}

Candidate *allocate_candidate(SetState &s) {
  Candidate *best = &s.candidates[0];
  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    Candidate &c = s.candidates[i];
    if (!c.valid)
      return &c;
    if ((c.awaiting_reuse && !best->awaiting_reuse) ||
        (c.awaiting_reuse == best->awaiting_reuse &&
         (c.confidence < best->confidence ||
          (c.confidence == best->confidence && c.last_event < best->last_event))))
      best = &c;
  }
  return best;
}

void record_eviction(SetState &s, uint64_t line) {
  const uint8_t context = current_signature(s);
  const uint8_t pressure = pressure_bucket(s);
  Candidate *c = find_candidate(s, line);
  if (!c) {
    c = allocate_candidate(s);
    memset(c, 0, sizeof(*c));
    c->valid = true;
    c->line = line;
  } else if (c->valid && bit_distance(c->signature, context) > 5 && c->confidence) {
    --c->confidence;
  }

  c->eviction_tick = s.demand_tick;
  c->last_event = s.demand_tick;
  c->signature = context;
  c->pressure = pressure;
  c->awaiting_reuse = true;
  c->issued = false;

  const int ep = s.eviction_pos;
  s.eviction_ticks[ep] = s.demand_tick;
  s.eviction_valid[ep] = 1;
  s.eviction_pos = static_cast<uint8_t>((ep + 1) % EVICTION_HISTORY);
  if (s.eviction_count < EVICTION_HISTORY)
    ++s.eviction_count;

  const int sp = s.signature_pos;
  s.signature_hashes[sp] = line_fingerprint(line);
  s.signature_valid[sp] = 1;
  s.signature_pos = static_cast<uint8_t>((sp + 1) % SIGNATURE_HISTORY);
  if (s.signature_count < SIGNATURE_HISTORY)
    ++s.signature_count;
}
}

void pf_init() {
  memset(sets, 0, sizeof(sets));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;
  SetState &s = sets[line & (NUM_SETS - 1)];
  ++s.demand_tick;

  Candidate *demanded = find_candidate(s, line);
  if (demanded && demanded->awaiting_reuse &&
      s.demand_tick >= demanded->eviction_tick &&
      s.demand_tick - demanded->eviction_tick <= CYCLE_HORIZON) {
    if (demanded->confidence < 7)
      ++demanded->confidence;
    if (useful_prefetch && demanded->confidence < 7)
      ++demanded->confidence;
    demanded->awaiting_reuse = false;
    demanded->issued = false;
    demanded->last_event = s.demand_tick;
  }

  const uint8_t context = current_signature(s);
  const uint8_t pressure = pressure_bucket(s);
  Candidate *best = nullptr;
  int best_score = -100000;

  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    Candidate &c = s.candidates[i];
    if (!c.valid || !c.awaiting_reuse || c.issued || c.line == line ||
        c.confidence < MIN_CONFIDENCE || s.demand_tick < c.eviction_tick ||
        s.demand_tick - c.eviction_tick > CYCLE_HORIZON)
      continue;

    const int pressure_delta = pressure > c.pressure ? pressure - c.pressure : c.pressure - pressure;
    const int signature_delta = bit_distance(context, c.signature);
    if (pressure_delta > 1 || signature_delta > 5)
      continue;

    const int score = static_cast<int>(c.confidence) * 8 - pressure_delta * 3 - signature_delta;
    if (score > best_score) {
      best_score = score;
      best = &c;
    }
  }

  if (best && prefetch_line(best->line << 6, 1) != 0)
    best->issued = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;
  const uint64_t line = addr >> 6;
  SetState &s = sets[line & (NUM_SETS - 1)];

  Candidate *filled = find_candidate(s, line);
  if (filled)
    filled->last_event = s.demand_tick;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    SetState &evicted_set = sets[evicted_line & (NUM_SETS - 1)];
    record_eviction(evicted_set, evicted_line);
  }
}