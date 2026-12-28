#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 512;
constexpr uint32_t TRACK_SETS = 128;
constexpr uint32_t TRACK_WAYS = 4;
enum : uint8_t { EMPTY = 0, PENDING = 1, FILLED = 2, USED = 3 };

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  uint16_t generation;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

static_assert(sizeof(IpEntry) == 32, "Unexpected IP table size");
static_assert(sizeof(TrackEntry) == 16, "Unexpected tracking entry size");
static_assert(IP_ENTRIES * sizeof(IpEntry) + TRACK_SETS * TRACK_WAYS * sizeof(TrackEntry) <= 32768,
              "Metadata budget exceeded");

IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_SETS][TRACK_WAYS];
uint8_t replacement[TRACK_SETS];

uint32_t hash_ip(uint64_t ip) {
  ip ^= ip >> 17;
  ip *= 0x9E3779B97F4A7C15ULL;
  ip ^= ip >> 29;
  return static_cast<uint32_t>(ip) & (IP_ENTRIES - 1);
}

uint32_t track_set(uint64_t line) {
  line ^= line >> 29;
  line *= 0x9E3779B97F4A7C15ULL;
  line ^= line >> 32;
  return static_cast<uint32_t>(line) & (TRACK_SETS - 1);
}

int find_tracked(uint64_t line) {
  const uint32_t set = track_set(line);
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    if (tracked[set][way].state != EMPTY && tracked[set][way].line == line)
      return static_cast<int>(set * TRACK_WAYS + way);
  }
  return -1;
}

TrackEntry &tracked_at(int index) {
  return tracked[static_cast<uint32_t>(index) / TRACK_WAYS]
                [static_cast<uint32_t>(index) % TRACK_WAYS];
}

void remember(uint64_t line, uint16_t owner, uint16_t generation) {
  const uint32_t set = track_set(line);
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    if (tracked[set][way].state != EMPTY && tracked[set][way].line == line)
      return;
  }
  uint32_t way = replacement[set]++ % TRACK_WAYS;
  for (uint32_t n = 0; n < TRACK_WAYS; ++n) {
    const uint32_t candidate = (way + n) % TRACK_WAYS;
    if (tracked[set][candidate].state == EMPTY) {
      way = candidate;
      break;
    }
  }
  tracked[set][way] = TrackEntry{line, owner, generation, PENDING};
}

void adjust_utility(const TrackEntry &t, int amount) {
  if (t.owner >= IP_ENTRIES) return;
  IpEntry &e = ip_table[t.owner];
  if (!e.valid || e.generation != t.generation) return;
  int value = static_cast<int>(e.utility) + amount;
  if (value > 12) value = 12;
  if (value < -8) value = -8;
  e.utility = static_cast<int8_t>(value);
}

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t &target) {
  const int64_t offset = static_cast<int64_t>(stride) * distance;
  const uint64_t max_line = UINT64_MAX >> 6;
  if (offset > 0) {
    const uint64_t amount = static_cast<uint64_t>(offset);
    if (line > max_line || amount > max_line - line) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-offset);
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}
}

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(tracked, 0, sizeof(tracked));
  memset(replacement, 0, sizeof(replacement));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  const int demand_index = find_tracked(line);
  if (demand_index >= 0) {
    TrackEntry &t = tracked_at(demand_index);
    if (useful_prefetch && t.state != USED) adjust_utility(t, 2);
    t.state = USED;
  }

  const uint32_t slot = hash_ip(ip);
  IpEntry &e = ip_table[slot];
  if (!e.valid || e.tag != ip) {
    uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    if (generation == 0) generation = 1;
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.generation = generation;
    e.valid = 1;
    return;
  }

  int32_t observed_stride = 0;
  if (line > e.last_line) {
    const uint64_t delta = line - e.last_line;
    if (delta <= 0x7fffffffULL) observed_stride = static_cast<int32_t>(delta);
  } else if (line < e.last_line) {
    const uint64_t delta = e.last_line - line;
    if (delta <= 0x7fffffffULL) observed_stride = -static_cast<int32_t>(delta);
  }
  e.last_line = line;

  if (observed_stride == 0) {
    e.stride = 0;
    e.confidence = 0;
    return;
  }
  if (observed_stride == e.stride) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.stride = observed_stride;
    e.confidence = 1;
  }
  if (e.confidence < 2) return;

  // Three lines preserves the reference behavior. Extend only after positive,
  // repeated evidence, and require a stable stride for the extra lookahead.
  int degree = 3;
  if (e.confidence >= 5 && e.utility >= 8) degree = 5;
  else if (e.confidence >= 4 && e.utility >= 4) degree = 4;

  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t target;
    if (!make_target(line, e.stride, distance, target)) break;
    // Physical pages need not be adjacent; retain page-safe prediction.
    if ((target >> 6) != (line >> 6)) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember(target, static_cast<uint16_t>(slot), e.generation);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int old_index = find_tracked(evicted_addr >> 6);
    if (old_index >= 0) {
      TrackEntry &old = tracked_at(old_index);
      if (old.state == FILLED) adjust_utility(old, -1);
      old.state = EMPTY;
    }
  }

  const int index = find_tracked(addr >> 6);
  if (index >= 0) {
    TrackEntry &t = tracked_at(index);
    if (prefetch) {
      if (t.state == PENDING) t.state = FILLED;
    } else {
      // A demand fill can race a previously accepted prefetch.
      t.state = USED;
    }
  }
}