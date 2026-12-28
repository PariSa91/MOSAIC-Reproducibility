#include "pf_api.h"

namespace {
constexpr int PC_TABLE_SIZE = 512;
constexpr int TRANSITION_TABLE_SIZE = 384;
constexpr int TRACK_TABLE_SIZE = 256;
constexpr int MAX_DELTA_LINES = 4096;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t last_delta;
  int32_t stride;
  uint8_t stride_conf;
  uint8_t has_delta;
  uint8_t valid;
  uint8_t generation;
  int8_t quality;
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
  uint16_t owner;
  uint8_t generation;
  uint8_t valid;
  uint8_t l1;
};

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
  return static_cast<int>(x % TRANSITION_TABLE_SIZE);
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
  } else if (entry.output_delta == output_delta) {
    if (entry.confidence < 7) ++entry.confidence;
  } else {
    entry.output_delta = output_delta;
    entry.confidence = 1;
  }
}

void adjust_quality(uint16_t owner, uint8_t generation, int amount) {
  if (owner >= PC_TABLE_SIZE) return;
  PcEntry &pc = pc_table[owner];
  if (!pc.valid || pc.generation != generation) return;
  int q = static_cast<int>(pc.quality) + amount;
  if (q < -4) q = -4;
  if (q > 6) q = 6;
  pc.quality = static_cast<int8_t>(q);
}

void clear_demanded(uint64_t line, int useful) {
  TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  if (!entry.valid || entry.line != line) return;
  if (useful && entry.l1)
    adjust_quality(entry.owner, entry.generation, 1);
  entry.valid = 0;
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

bool already_tracked(uint64_t line) {
  const TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  return entry.valid && entry.line == line;
}

void remember_target(uint64_t line, int owner, uint8_t generation, int l1) {
  TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  entry.line = line;
  entry.owner = static_cast<uint16_t>(owner);
  entry.generation = generation;
  entry.valid = 1;
  entry.l1 = static_cast<uint8_t>(l1 != 0);
}

void add_candidate(uint64_t target, uint64_t current, uint64_t *candidates,
                   int &count, int capacity) {
  if (target == current || target > (UINT64_MAX >> 6)) return;
  for (int i = 0; i < count; ++i)
    if (candidates[i] == target) return;
  if (count < capacity) candidates[count++] = target;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(transition_table, 0, sizeof(transition_table));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  clear_demanded(line, useful_prefetch);

  const int pc_index = static_cast<int>(ip % PC_TABLE_SIZE);
  PcEntry &pc = pc_table[pc_index];
  if (!pc.valid || pc.ip != ip) {
    pc.ip = ip;
    pc.last_line = line;
    pc.last_delta = 0;
    pc.stride = 0;
    pc.stride_conf = 0;
    pc.has_delta = 0;
    pc.valid = 1;
    ++pc.generation;
    pc.quality = 0;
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

  const uint64_t previous_line = pc.last_line;
  pc.last_line = line;
  if (observed_delta == 0) {
    pc.has_delta = 0;
    pc.stride = 0;
    pc.stride_conf = 0;
    return;
  }

  if (pc.stride == observed_delta) {
    if (pc.stride_conf < 7) ++pc.stride_conf;
  } else {
    pc.stride = observed_delta;
    pc.stride_conf = 1;
  }

  if (pc.has_delta)
    train_transition(ip, pc.last_delta, observed_delta);
  pc.last_delta = observed_delta;
  pc.has_delta = 1;

  uint64_t candidates[4];
  int candidate_count = 0;

  // Stable strides are inexpensive and usually more reliable than a learned
  // irregular transition, so add them first.
  const int stride_threshold = (pc.quality < 0) ? 3 : 2;
  if (pc.stride_conf >= stride_threshold) {
    uint64_t target = line;
    for (int d = 1; d <= 3; ++d) {
      uint64_t next_target = 0;
      if (!make_target(target, pc.stride, next_target)) break;
      // Avoid extrapolating a simple stream across a physical 4 KiB page.
      if ((next_target >> 6) != (line >> 6)) break;
      target = next_target;
      add_candidate(target, line, candidates, candidate_count, 4);
    }
  }

  // Follow only well-repeated delta transitions, with a short bounded chain.
  const uint8_t transition_threshold = (pc.quality < 0) ? 4 : 3;
  uint64_t target = line;
  int32_t input_delta = observed_delta;
  for (int depth = 0; depth < 3 && candidate_count < 4; ++depth) {
    TransitionEntry *prediction = find_transition(ip, input_delta);
    if (!prediction || prediction->confidence < transition_threshold) break;
    uint64_t next_target = 0;
    if (!make_target(target, prediction->output_delta, next_target)) break;
    target = next_target;
    input_delta = prediction->output_delta;
    add_candidate(target, line, candidates, candidate_count, 4);
  }

  int limit = (pc.quality >= 2) ? 4 : ((pc.quality >= 0) ? 2 : 1);
  if (pc.stride_conf >= 5 && limit < 3) limit = 3;

  int issued = 0;
  for (int i = 0; i < candidate_count && issued < limit; ++i) {
    const uint64_t target_line = candidates[i];
    if (already_tracked(target_line)) continue;
    const int fill_l1 = (issued < 2) ? 1 : 0;
    if (prefetch_line(target_line << 6, fill_l1) == 0) break;
    remember_target(target_line, pc_index, pc.generation, fill_l1);
    ++issued;
  }

  (void)previous_line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr == 0) return;

  const uint64_t evicted_line = evicted_addr >> 6;
  TrackEntry &entry = tracked[evicted_line % TRACK_TABLE_SIZE];
  if (entry.valid && entry.line == evicted_line) {
    if (entry.l1)
      adjust_quality(entry.owner, entry.generation, -1);
    entry.valid = 0;
  }
}