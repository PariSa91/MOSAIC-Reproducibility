#include "pf_api.h"

namespace {
constexpr int PC_TABLE_SIZE = 384;
constexpr int TRANSITION_TABLE_SIZE = 512;
constexpr int TRACK_TABLE_SIZE = 512;
constexpr int MAX_DELTA_LINES = 4096;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t last_delta;
  int32_t stride;
  uint8_t valid;
  uint8_t has_delta;
  uint8_t stride_confidence;
  uint8_t aggressiveness;
  uint32_t reserved;
};

struct TransitionEntry {
  uint64_t ip;
  int32_t input_delta;
  int32_t output_delta;
  uint8_t confidence;
  uint8_t valid;
  uint8_t reserved[6];
};

struct TrackEntry {
  uint64_t line;
  uint32_t owner_tag;
  uint16_t owner_index;
  uint8_t useful;
  uint8_t valid;
};

static_assert(sizeof(PcEntry) == 32, "unexpected PcEntry size");
static_assert(sizeof(TransitionEntry) == 24, "unexpected TransitionEntry size");
static_assert(sizeof(TrackEntry) == 16, "unexpected TrackEntry size");
static_assert(PC_TABLE_SIZE * sizeof(PcEntry) +
              TRANSITION_TABLE_SIZE * sizeof(TransitionEntry) +
              TRACK_TABLE_SIZE * sizeof(TrackEntry) <= 32768,
              "prefetcher metadata exceeds budget");

PcEntry pc_table[PC_TABLE_SIZE];
TransitionEntry transition_table[TRANSITION_TABLE_SIZE];
TrackEntry tracked[TRACK_TABLE_SIZE];

uint32_t pc_fingerprint(uint64_t ip) {
  return static_cast<uint32_t>(ip) ^ static_cast<uint32_t>(ip >> 32);
}

int transition_index(uint64_t ip, int32_t delta) {
  uint32_t x = pc_fingerprint(ip) ^ static_cast<uint32_t>(delta);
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

bool add_delta(uint64_t line, int32_t delta, uint64_t &target) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint32_t>(delta);
    if (line > (UINT64_MAX >> 6) - amount) return false;
    target = line + amount;
    return true;
  }
  if (delta < 0) {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (line < amount) return false;
    target = line - amount;
    return true;
  }
  return false;
}

bool tracked_line(uint64_t line) {
  const TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  return entry.valid && entry.line == line;
}

void adjust_aggressiveness(uint16_t owner, uint32_t fingerprint, int amount) {
  if (owner >= PC_TABLE_SIZE) return;
  PcEntry &pc = pc_table[owner];
  if (!pc.valid || pc_fingerprint(pc.ip) != fingerprint) return;
  int value = static_cast<int>(pc.aggressiveness) + amount;
  if (value < 0) value = 0;
  if (value > 7) value = 7;
  pc.aggressiveness = static_cast<uint8_t>(value);
}

void remember_target(uint64_t line, int owner) {
  TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  entry.line = line;
  entry.owner_index = static_cast<uint16_t>(owner);
  entry.owner_tag = pc_fingerprint(pc_table[owner].ip);
  entry.useful = 0;
  entry.valid = 1;
}

bool issue_target(uint64_t line, int owner, int fill_l1) {
  if (tracked_line(line)) return true;
  if (prefetch_line(line << 6, fill_l1) == 0) return false;
  remember_target(line, owner);
  return true;
}

int stride_degree(const PcEntry &pc) {
  if (pc.aggressiveness >= 5) return 4;
  if (pc.aggressiveness >= 3) return 3;
  return 1;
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
  TrackEntry &demand_track = tracked[line % TRACK_TABLE_SIZE];
  if (demand_track.valid && demand_track.line == line) {
    if (useful_prefetch) {
      adjust_aggressiveness(demand_track.owner_index, demand_track.owner_tag, 1);
    }
    demand_track.valid = 0;
  }

  const int index = static_cast<int>(ip % PC_TABLE_SIZE);
  PcEntry &pc = pc_table[index];
  if (!pc.valid || pc.ip != ip) {
    pc.ip = ip;
    pc.last_line = line;
    pc.last_delta = 0;
    pc.stride = 0;
    pc.valid = 1;
    pc.has_delta = 0;
    pc.stride_confidence = 0;
    pc.aggressiveness = 3;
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
    pc.stride_confidence = 0;
    return;
  }

  if (pc.has_delta) {
    train_transition(ip, pc.last_delta, observed_delta);
    if (observed_delta == pc.stride) {
      if (pc.stride_confidence < 7) ++pc.stride_confidence;
    } else {
      pc.stride = observed_delta;
      pc.stride_confidence = 1;
    }
  } else {
    pc.stride = observed_delta;
    pc.stride_confidence = 1;
  }
  pc.last_delta = observed_delta;
  pc.has_delta = 1;

  // A repeatedly observed fixed stride is the preferred, higher-confidence path.
  if (pc.stride_confidence >= 2 && pc.stride != 0) {
    const int degree = stride_degree(pc);
    for (int d = 1; d <= degree; ++d) {
      uint64_t target = 0;
      const int64_t scaled = static_cast<int64_t>(pc.stride) * d;
      if (scaled > MAX_DELTA_LINES || scaled < -MAX_DELTA_LINES) break;
      if (!add_delta(line, static_cast<int32_t>(scaled), target)) break;
      if (!issue_target(target, index, 1)) break;
    }
    return;
  }

  // For unstable strides, follow only well-trained per-PC delta transitions.
  uint64_t target = line;
  int32_t delta = observed_delta;
  const int degree = (pc.aggressiveness >= 5) ? 4 : 2;
  for (int distance = 1; distance <= degree; ++distance) {
    TransitionEntry *prediction = find_transition(ip, delta);
    if (!prediction || prediction->confidence < 3) break;
    delta = prediction->output_delta;
    uint64_t next_target = 0;
    if (!add_delta(target, delta, next_target)) break;
    target = next_target;
    const int fill_l1 = (distance == 1) ? 1 : 0;
    if (!issue_target(target, index, fill_l1)) break;
  }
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
    if (!entry.useful)
      adjust_aggressiveness(entry.owner_index, entry.owner_tag, -1);
    entry.valid = 0;
  }
}