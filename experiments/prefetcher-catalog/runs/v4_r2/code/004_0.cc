#include "pf_api.h"

namespace {
#define PHASE_CONF_THRESHOLD 3
#define PHASE_LEAD_EVENTS 48

constexpr int PERIOD_COUNT = 3;
constexpr uint16_t PERIODS[PERIOD_COUNT] = {128, 512, 2048};
constexpr int WHEEL_OFFSETS[PERIOD_COUNT] = {0, 128, 640};
constexpr int WHEEL_SIZE = 2688;
constexpr int SET_COUNT = 128;
constexpr int WAYS = 3;
constexpr int ENTRY_COUNT = SET_COUNT * WAYS;
constexpr int EMPTY_REF = 0xffff;
constexpr uint32_t PHASE_TOLERANCE = 8;
constexpr uint8_t MIN_LEAD = 8;

struct Entry {
  uint64_t line;
  uint32_t last_seen[PERIOD_COUNT];
  uint32_t last_request;
  uint32_t last_touch;
  uint16_t phase[PERIOD_COUNT];
  int8_t score[PERIOD_COUNT];
  uint8_t confidence[PERIOD_COUNT];
  uint8_t lead[PERIOD_COUNT];
  uint8_t generation;
  uint8_t seen_mask;
  uint8_t valid;
  uint8_t has_request;
  uint8_t pending;
  uint8_t prefetched;
  uint8_t source;
  uint8_t prefetched_source;
};

struct Candidate {
  uint16_t index;
  uint8_t period_index;
  int strength;
};

Entry entries[ENTRY_COUNT];
uint16_t wheel[WHEEL_SIZE][2];
uint32_t load_ordinal;

uint32_t hash_line(uint64_t line) {
  line ^= line >> 17;
  line *= 0x9e3779b97f4a7c15ULL;
  line ^= line >> 29;
  return static_cast<uint32_t>(line);
}

int find_entry(uint64_t line, bool create) {
  const int base = static_cast<int>(hash_line(line) % SET_COUNT) * WAYS;
  int victim = base;
  int weakest = 0x7fffffff;
  for (int way = 0; way < WAYS; ++way) {
    const int idx = base + way;
    Entry &e = entries[idx];
    if (e.valid && e.line == line) return idx;
    if (!e.valid) {
      victim = idx;
      weakest = -1;
      break;
    }
    int confidence_sum = 0;
    int score_sum = 0;
    for (int p = 0; p < PERIOD_COUNT; ++p) {
      confidence_sum += e.confidence[p];
      score_sum += e.score[p];
    }
    const uint32_t age = load_ordinal - e.last_touch;
    const int value = confidence_sum * 16 + score_sum * 2 -
                      static_cast<int>(age > 1000000U ? 1000000U : age / 64U);
    if (value < weakest) {
      weakest = value;
      victim = idx;
    }
  }
  if (!create) return -1;

  Entry &e = entries[victim];
  const uint8_t next_generation = static_cast<uint8_t>((e.generation % 127U) + 1U);
  memset(&e, 0, sizeof(e));
  e.generation = next_generation;
  e.valid = 1;
  e.line = line;
  e.last_touch = load_ordinal;
  for (int p = 0; p < PERIOD_COUNT; ++p) {
    e.lead[p] = static_cast<uint8_t>(std::min<int>(PHASE_LEAD_EVENTS, PERIODS[p] / 3));
  }
  return victim;
}

uint16_t make_ref(int index, uint8_t generation) {
  return static_cast<uint16_t>((static_cast<uint16_t>(generation) << 9) |
                               static_cast<uint16_t>(index));
}

int decode_index(uint16_t ref) { return static_cast<int>(ref & 0x01ffU); }
uint8_t decode_generation(uint16_t ref) { return static_cast<uint8_t>(ref >> 9); }

uint16_t trigger_phase(const Entry &e, int p) {
  const uint16_t period = PERIODS[p];
  const uint16_t lead = static_cast<uint16_t>(e.lead[p] % period);
  return static_cast<uint16_t>((e.phase[p] + period - lead) % period);
}

int candidate_strength(const Entry &e, int p) {
  return static_cast<int>(e.confidence[p]) * 8 + static_cast<int>(e.score[p]);
}

void add_to_wheel(int index, int p) {
  Entry &e = entries[index];
  if (!e.valid || e.confidence[p] < PHASE_CONF_THRESHOLD) return;
  const int slot = WHEEL_OFFSETS[p] + trigger_phase(e, p);
  const uint16_t ref = make_ref(index, e.generation);
  uint16_t &a = wheel[slot][0];
  uint16_t &b = wheel[slot][1];
  if (a == ref || b == ref) return;
  if (a == EMPTY_REF) { a = ref; return; }
  if (b == EMPTY_REF) { b = ref; return; }

  int replace = -1;
  int weakest = 0x7fffffff;
  for (int k = 0; k < 2; ++k) {
    const uint16_t old_ref = wheel[slot][k];
    const int old_index = decode_index(old_ref);
    const uint8_t old_generation = decode_generation(old_ref);
    if (old_index >= ENTRY_COUNT || !entries[old_index].valid ||
        entries[old_index].generation != old_generation) {
      replace = k;
      break;
    }
    const Entry &old = entries[old_index];
    int old_period = -1;
    for (int q = 0; q < PERIOD_COUNT; ++q) {
      if (WHEEL_OFFSETS[q] + trigger_phase(old, q) == slot) {
        old_period = q;
        break;
      }
    }
    const int strength = old_period >= 0 ? candidate_strength(old, old_period) : -1000;
    if (strength < weakest) {
      weakest = strength;
      replace = k;
    }
  }
  if (replace >= 0 && candidate_strength(e, p) >= weakest)
    wheel[slot][replace] = ref;
}

uint32_t circular_distance(uint32_t a, uint32_t b, uint32_t period) {
  const uint32_t direct = a > b ? a - b : b - a;
  return std::min(direct, period - direct);
}

void adjust_score(Entry &e, int p, int delta) {
  const int value = std::max(-8, std::min(8, static_cast<int>(e.score[p]) + delta));
  e.score[p] = static_cast<int8_t>(value);
}

void adapt_lead(Entry &e, int p, int delta) {
  const int maximum = std::max<int>(MIN_LEAD, PERIODS[p] / 3);
  const int value = std::max<int>(MIN_LEAD,
      std::min(maximum, static_cast<int>(e.lead[p]) + delta));
  e.lead[p] = static_cast<uint8_t>(value);
  add_to_wheel(static_cast<int>(&e - entries), p);
}

void update_phase(Entry &e, int index, int p) {
  const uint16_t period = PERIODS[p];
  const uint16_t now_phase = static_cast<uint16_t>(load_ordinal % period);
  const uint8_t bit = static_cast<uint8_t>(1U << p);
  if ((e.seen_mask & bit) == 0) {
    e.seen_mask = static_cast<uint8_t>(e.seen_mask | bit);
    e.phase[p] = now_phase;
    e.last_seen[p] = load_ordinal;
    return;
  }

  const uint32_t interval = load_ordinal - e.last_seen[p];
  const uint32_t phase_error = circular_distance(e.phase[p], now_phase, period);
  const uint32_t interval_error = interval > period ? interval - period : period - interval;
  if (interval_error <= PHASE_TOLERANCE && phase_error <= PHASE_TOLERANCE) {
    if (e.confidence[p] < 7) ++e.confidence[p];
    if (e.score[p] < 0) ++e.score[p];
    int difference = static_cast<int>(now_phase) - static_cast<int>(e.phase[p]);
    if (difference > static_cast<int>(period / 2)) difference -= period;
    if (difference < -static_cast<int>(period / 2)) difference += period;
    int adjusted = static_cast<int>(e.phase[p]) + difference / 4;
    while (adjusted < 0) adjusted += period;
    while (adjusted >= period) adjusted -= period;
    e.phase[p] = static_cast<uint16_t>(adjusted);
  } else {
    if (e.confidence[p] > 0) --e.confidence[p];
    e.phase[p] = now_phase;
  }
  e.last_seen[p] = load_ordinal;
  if (e.confidence[p] >= PHASE_CONF_THRESHOLD) add_to_wheel(index, p);
}

} // namespace

void pf_init() {
  memset(entries, 0, sizeof(entries));
  for (int i = 0; i < WHEEL_SIZE; ++i) {
    wheel[i][0] = EMPTY_REF;
    wheel[i][1] = EMPTY_REF;
  }
  load_ordinal = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_ordinal;
  const uint64_t line = addr >> 6;
  int index = find_entry(line, true);
  Entry &demand_entry = entries[index];
  demand_entry.last_touch = load_ordinal;

  if (useful_prefetch && demand_entry.prefetched) {
    const int source = demand_entry.prefetched_source % PERIOD_COUNT;
    adjust_score(demand_entry, source, 2);
    adapt_lead(demand_entry, source, -2);
    demand_entry.prefetched = 0;
    demand_entry.pending = 0;
  } else if (!cache_hit && demand_entry.pending) {
    const int source = demand_entry.source % PERIOD_COUNT;
    adjust_score(demand_entry, source, -2);
    adapt_lead(demand_entry, source, 8);
    demand_entry.pending = 0;
  } else if (cache_hit) {
    demand_entry.pending = 0;
  }

  if (cache_hit && demand_entry.prefetched && useful_prefetch) {
    demand_entry.prefetched = 0;
  }

  for (int p = 0; p < PERIOD_COUNT; ++p) update_phase(demand_entry, index, p);

  Candidate candidates[PERIOD_COUNT * 2];
  int candidate_count = 0;
  for (int p = 0; p < PERIOD_COUNT; ++p) {
    const uint16_t phase = static_cast<uint16_t>(load_ordinal % PERIODS[p]);
    const int slot = WHEEL_OFFSETS[p] + phase;
    for (int k = 0; k < 2; ++k) {
      const uint16_t ref = wheel[slot][k];
      if (ref == EMPTY_REF) continue;
      const int idx = decode_index(ref);
      if (idx >= ENTRY_COUNT) continue;
      Entry &e = entries[idx];
      if (!e.valid || e.generation != decode_generation(ref) ||
          e.confidence[p] < PHASE_CONF_THRESHOLD ||
          trigger_phase(e, p) != phase || e.score[p] <= -3) continue;
      bool duplicate = false;
      for (int n = 0; n < candidate_count; ++n)
        if (candidates[n].index == idx && candidates[n].period_index == p) duplicate = true;
      if (duplicate) continue;
      candidates[candidate_count].index = static_cast<uint16_t>(idx);
      candidates[candidate_count].period_index = static_cast<uint8_t>(p);
      candidates[candidate_count].strength = candidate_strength(e, p);
      ++candidate_count;
    }
  }

  bool consumed[PERIOD_COUNT * 2] = {false, false, false, false, false, false};
  int accepted = 0;
  while (accepted < 2) {
    int best = -1;
    for (int n = 0; n < candidate_count; ++n) {
      if (consumed[n]) continue;
      if (best < 0 || candidates[n].strength > candidates[best].strength) best = n;
    }
    if (best < 0) break;
    consumed[best] = true;
    const int idx = candidates[best].index;
    const int p = candidates[best].period_index;
    Entry &e = entries[idx];
    const uint32_t age = load_ordinal - e.last_request;
    if (e.pending || (e.has_request && age < PERIODS[p])) continue;
    if (prefetch_line(e.line << 6, 1) != 0) {
      e.pending = 1;
      e.source = static_cast<uint8_t>(p);
      e.last_request = load_ordinal;
      e.has_request = 1;
      ++accepted;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    const int old_index = find_entry(evicted_addr >> 6, false);
    if (old_index >= 0) {
      Entry &old = entries[old_index];
      if (old.prefetched) {
        adjust_score(old, old.prefetched_source % PERIOD_COUNT, -2);
        old.prefetched = 0;
      }
    }
  }
  if (prefetch) {
    const int index = find_entry(addr >> 6, false);
    if (index >= 0) {
      Entry &e = entries[index];
      e.prefetched = 1;
      e.prefetched_source = e.source;
      e.pending = 0;
    }
  }
}