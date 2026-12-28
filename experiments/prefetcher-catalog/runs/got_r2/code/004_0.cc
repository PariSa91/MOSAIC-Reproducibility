#include "pf_api.h"

namespace {
constexpr int PC_TABLE_SIZE = 512;
constexpr int TRANSITION_TABLE_SIZE = 512;
constexpr int TRACK_TABLE_SIZE = 256;
constexpr int MAX_DELTA_LINES = 4096;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t last_delta;
  uint8_t valid;
  uint8_t has_delta;
};

struct TransitionEntry {
  uint64_t ip;
  int32_t input_delta;
  int32_t output_delta;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint8_t valid;
};

static_assert(sizeof(PcEntry) == 24, "unexpected PcEntry size");
static_assert(sizeof(TransitionEntry) == 24, "unexpected TransitionEntry size");
static_assert(sizeof(TrackEntry) == 16, "unexpected TrackEntry size");
static_assert(PC_TABLE_SIZE * sizeof(PcEntry) +
              TRANSITION_TABLE_SIZE * sizeof(TransitionEntry) +
              TRACK_TABLE_SIZE * sizeof(TrackEntry) <= 32768,
              "prefetcher metadata exceeds budget");

PcEntry pc_table[PC_TABLE_SIZE];
TransitionEntry transition_table[TRANSITION_TABLE_SIZE];
TrackEntry tracked[TRACK_TABLE_SIZE];

int transition_index(uint64_t ip, int32_t delta) {
  uint32_t x = static_cast<uint32_t>(ip) ^ static_cast<uint32_t>(ip >> 32) ^
               static_cast<uint32_t>(delta);
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return static_cast<int>(x & (TRANSITION_TABLE_SIZE - 1));
}

TransitionEntry *find_transition(uint64_t ip, int32_t input_delta) {
  TransitionEntry &entry = transition_table[transition_index(ip, input_delta)];
  if (entry.valid && entry.ip == ip && entry.input_delta == input_delta)
    return &entry;
  return nullptr;
}

void train_transition(uint64_t ip, int32_t input_delta, int32_t output_delta) {
  TransitionEntry &entry = transition_table[transition_index(ip, input_delta)];
  if (!entry.valid || entry.ip != ip || entry.input_delta != input_delta) {
    entry.ip = ip;
    entry.input_delta = input_delta;
    entry.output_delta = output_delta;
    entry.confidence = 1;
    entry.valid = 1;
    return;
  }

  if (entry.output_delta == output_delta) {
    if (entry.confidence < 7) ++entry.confidence;
  } else {
    entry.output_delta = output_delta;
    entry.confidence = 1;
  }
}

bool make_target(uint64_t line, int32_t delta, uint64_t &target) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else if (delta < 0) {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (line < amount) return false;
    target = line - amount;
  } else {
    return false;
  }
  return target <= (UINT64_MAX >> 6);
}

bool is_tracked(uint64_t line) {
  const TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  return entry.valid && entry.line == line;
}

void remember_target(uint64_t line) {
  TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  entry.line = line;
  entry.valid = 1;
}

void clear_tracked(uint64_t line) {
  TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  if (entry.valid && entry.line == line) entry.valid = 0;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(transition_table, 0, sizeof(transition_table));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  clear_tracked(line);

  PcEntry &pc = pc_table[ip % PC_TABLE_SIZE];
  if (!pc.valid || pc.ip != ip) {
    pc.ip = ip;
    pc.last_line = line;
    pc.last_delta = 0;
    pc.has_delta = 0;
    pc.valid = 1;
    return;
  }

  if (line == pc.last_line) return;

  int32_t observed_delta = 0;
  if (line > pc.last_line) {
    const uint64_t diff = line - pc.last_line;
    if (diff <= MAX_DELTA_LINES) observed_delta = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = pc.last_line - line;
    if (diff <= MAX_DELTA_LINES) observed_delta = -static_cast<int32_t>(diff);
  }

  pc.last_line = line;
  if (observed_delta == 0) {
    pc.has_delta = 0;
    return;
  }

  if (pc.has_delta)
    train_transition(ip, pc.last_delta, observed_delta);
  pc.last_delta = observed_delta;
  pc.has_delta = 1;

  // Walk the learned delta-transition chain. Keep near predictions in L1;
  // use L2-only requests for farther lookahead to limit L1 pollution.
  uint64_t target = line;
  int32_t current_delta = observed_delta;
  for (int distance = 1; distance <= 4; ++distance) {
    TransitionEntry *prediction = find_transition(ip, current_delta);
    if (!prediction || prediction->confidence < 2) break;

    const int32_t next_delta = prediction->output_delta;
    uint64_t next_target = 0;
    if (!make_target(target, next_delta, next_target)) break;
    target = next_target;
    current_delta = next_delta;

    if (target == line || is_tracked(target)) continue;

    const int fill_l1 = (distance <= 2) ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) == 0) break;
    remember_target(target);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) clear_tracked(evicted_addr >> 6);
}