#include "pf_api.h"

#define MIN_SUPPORT 3

namespace {
constexpr unsigned SOURCE_SETS = 128;
constexpr unsigned SOURCE_WAYS = 4;
constexpr unsigned TARGETS_PER_SOURCE = 2;
constexpr unsigned HISTORY_SIZE = 12;
constexpr unsigned REQUEST_HISTORY_SIZE = 64;
constexpr unsigned L1_SETS = 64;
constexpr unsigned L1_WAYS = 12;

struct TargetEntry {
  uint64_t line;
  uint8_t positive;
  uint8_t negative;
  uint8_t lag_short;
  uint8_t lag_middle;
  uint8_t lag_long;
  bool valid;
};

struct SourceEntry {
  uint64_t line;
  TargetEntry targets[TARGETS_PER_SOURCE];
  uint32_t stamp;
  bool valid;
};

struct HistoryEntry {
  uint64_t line;
  uint32_t event;
  bool valid;
};

struct RequestEntry {
  uint64_t line;
  uint32_t event;
  bool valid;
};

SourceEntry source_table[SOURCE_SETS][SOURCE_WAYS];
HistoryEntry demand_history[HISTORY_SIZE];
RequestEntry request_history[REQUEST_HISTORY_SIZE];
uint64_t l1_lines[L1_SETS][L1_WAYS];
bool l1_valid[L1_SETS][L1_WAYS];
uint32_t event_number;
unsigned history_cursor;
unsigned request_cursor;

uint32_t hash_line(uint64_t line) {
  uint64_t x = line;
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}

SourceEntry &get_source(uint64_t line) {
  SourceEntry *bucket = source_table[hash_line(line) % SOURCE_SETS];
  for (unsigned w = 0; w < SOURCE_WAYS; ++w) {
    if (bucket[w].valid && bucket[w].line == line) {
      bucket[w].stamp = event_number;
      return bucket[w];
    }
  }

  unsigned victim = 0;
  bool found_invalid = false;
  for (unsigned w = 0; w < SOURCE_WAYS; ++w) {
    if (!bucket[w].valid) {
      victim = w;
      found_invalid = true;
      break;
    }
    if (bucket[w].stamp < bucket[victim].stamp) victim = w;
  }
  (void)found_invalid;
  SourceEntry &entry = bucket[victim];
  memset(&entry, 0, sizeof(entry));
  entry.line = line;
  entry.stamp = event_number;
  entry.valid = true;
  return entry;
}

bool appeared_recently(uint64_t line) {
  for (unsigned i = 0; i < HISTORY_SIZE; ++i) {
    const HistoryEntry &h = demand_history[i];
    if (h.valid && h.line == line && event_number - h.event <= HISTORY_SIZE)
      return true;
  }
  return false;
}

bool in_l1(uint64_t line) {
  unsigned set = static_cast<unsigned>(line & (L1_SETS - 1));
  for (unsigned way = 0; way < L1_WAYS; ++way)
    if (l1_valid[set][way] && l1_lines[set][way] == line) return true;
  return false;
}

bool requested_recently(uint64_t line) {
  for (unsigned i = 0; i < REQUEST_HISTORY_SIZE; ++i) {
    const RequestEntry &r = request_history[i];
    if (r.valid && r.line == line && event_number - r.event <= REQUEST_HISTORY_SIZE)
      return true;
  }
  return false;
}

void remember_request(uint64_t line) {
  RequestEntry &r = request_history[request_cursor++ % REQUEST_HISTORY_SIZE];
  r.line = line;
  r.event = event_number;
  r.valid = true;
}

void increment_sat(uint8_t &value) {
  if (value < 15) ++value;
}

TargetEntry &get_target(SourceEntry &source, uint64_t line) {
  for (unsigned i = 0; i < TARGETS_PER_SOURCE; ++i)
    if (source.targets[i].valid && source.targets[i].line == line)
      return source.targets[i];

  for (unsigned i = 0; i < TARGETS_PER_SOURCE; ++i) {
    if (!source.targets[i].valid) {
      TargetEntry &target = source.targets[i];
      memset(&target, 0, sizeof(target));
      target.line = line;
      target.valid = true;
      return target;
    }
  }

  unsigned victim = 0;
  int weakest = 1000;
  for (unsigned i = 0; i < TARGETS_PER_SOURCE; ++i) {
    const TargetEntry &t = source.targets[i];
    int strength = static_cast<int>(t.positive) - static_cast<int>(t.negative);
    if (strength < weakest) {
      weakest = strength;
      victim = i;
    }
  }
  TargetEntry &target = source.targets[victim];
  memset(&target, 0, sizeof(target));
  target.line = line;
  target.valid = true;
  return target;
}

void learn_one_direction(uint64_t source_line, uint64_t target_line, unsigned lag) {
  if (source_line == target_line) return;
  SourceEntry &source = get_source(source_line);
  TargetEntry &target = get_target(source, target_line);
  increment_sat(target.positive);
  if (target.negative) --target.negative;
  if (lag <= 2)
    increment_sat(target.lag_short);
  else if (lag <= 6)
    increment_sat(target.lag_middle);
  else
    increment_sat(target.lag_long);
}

void learn_pair(uint64_t a, uint64_t b, unsigned lag) {
  learn_one_direction(a, b, lag);
  learn_one_direction(b, a, lag);
}

void update_negative_evidence(uint64_t source_line) {
  SourceEntry &source = get_source(source_line);
  for (unsigned i = 0; i < TARGETS_PER_SOURCE; ++i) {
    TargetEntry &target = source.targets[i];
    if (target.valid && !appeared_recently(target.line))
      increment_sat(target.negative);
  }
}

void learn_from_recent_window(uint64_t line) {
  for (unsigned i = 0; i < HISTORY_SIZE; ++i) {
    const HistoryEntry &h = demand_history[i];
    if (!h.valid || h.line == line) continue;
    uint32_t lag = event_number - h.event;
    if (lag == 0 || lag > HISTORY_SIZE) continue;

    // Count each prior line once, using its most recent occurrence for lag.
    bool newer_duplicate = false;
    for (unsigned j = 0; j < HISTORY_SIZE; ++j) {
      if (j == i || !demand_history[j].valid || demand_history[j].line != h.line)
        continue;
      uint32_t other_lag = event_number - demand_history[j].event;
      if (other_lag < lag) {
        newer_duplicate = true;
        break;
      }
    }
    if (!newer_duplicate) learn_pair(line, h.line, lag);
  }
}

void issue_best_candidate(uint64_t source_line) {
  SourceEntry &source = get_source(source_line);
  int best_index = -1;
  int best_score = -1;
  int best_net = 0;
  unsigned best_timely = 0;
  unsigned best_total_lag = 0;

  for (unsigned i = 0; i < TARGETS_PER_SOURCE; ++i) {
    const TargetEntry &t = source.targets[i];
    if (!t.valid || t.positive < MIN_SUPPORT) continue;
    int net = static_cast<int>(t.positive) - static_cast<int>(t.negative);
    if (net < 2 || t.line == source_line) continue;
    if (appeared_recently(t.line) || in_l1(t.line) || requested_recently(t.line))
      continue;

    unsigned timely = static_cast<unsigned>(t.lag_middle) + t.lag_long;
    unsigned total_lag = timely + t.lag_short;
    int score = net * 8 + static_cast<int>(timely) * 2 + t.positive;
    if (score > best_score) {
      best_score = score;
      best_index = static_cast<int>(i);
      best_net = net;
      best_timely = timely;
      best_total_lag = total_lag;
    }
  }

  if (best_index < 0) return;
  const uint64_t target_line = source.targets[best_index].line;
  bool high_confidence = best_net >= 4 && best_timely >= 2 &&
                         best_total_lag != 0 && best_timely * 2 >= best_total_lag;
  int accepted = prefetch_line(target_line << 6, high_confidence ? 1 : 0);
  if (accepted) remember_request(target_line);
}
}

void pf_init() {
  memset(source_table, 0, sizeof(source_table));
  memset(demand_history, 0, sizeof(demand_history));
  memset(request_history, 0, sizeof(request_history));
  memset(l1_lines, 0, sizeof(l1_lines));
  memset(l1_valid, 0, sizeof(l1_valid));
  event_number = 0;
  history_cursor = 0;
  request_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  ++event_number;
  uint64_t line = addr >> 6;

  // Repeated source accesses provide negative evidence for candidates absent
  // from that source's recent demand context.
  update_negative_evidence(line);
  learn_from_recent_window(line);
  issue_best_candidate(line);

  HistoryEntry &h = demand_history[history_cursor++ % HISTORY_SIZE];
  h.line = line;
  h.event = event_number;
  h.valid = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)prefetch;
  (void)evicted_addr;
  if (set < 0 || set >= static_cast<int>(L1_SETS) ||
      way < 0 || way >= static_cast<int>(L1_WAYS))
    return;
  unsigned s = static_cast<unsigned>(set);
  unsigned w = static_cast<unsigned>(way);
  l1_lines[s][w] = addr >> 6;
  l1_valid[s][w] = true;
}