#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 512;
constexpr uint32_t TRACK_SETS = 256;
constexpr uint32_t TRACK_WAYS = 4;
enum : uint8_t { TRACK_EMPTY = 0, TRACK_PENDING = 1, TRACK_FILLED = 2 };

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  uint8_t generation;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint8_t generation;
  uint8_t state;
};

static_assert(sizeof(IpEntry) == 24, "Unexpected IP table size");
static_assert(sizeof(TrackEntry) == 16, "Unexpected tracking table size");
IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_SETS][TRACK_WAYS];
uint8_t replacement[TRACK_SETS];

uint32_t hash_ip(uint64_t ip) {
  ip ^= ip >> 17;
  ip *= 0x9E3779B97F4A7C15ULL;
  ip ^= ip >> 29;
  return static_cast<uint32_t>(ip) & (IP_ENTRIES - 1);
}

uint32_t hash_line(uint64_t line) {
  line ^= line >> 29;
  line *= 0x9E3779B97F4A7C15ULL;
  line ^= line >> 32;
  return static_cast<uint32_t>(line) & (TRACK_SETS - 1);
}

int find_tracked(uint64_t line) {
  const uint32_t set = hash_line(line);
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    const TrackEntry &entry = tracked[set][way];
    if (entry.state != TRACK_EMPTY && entry.line == line)
      return static_cast<int>(way);
  }
  return -1;
}

void erase_tracked(uint64_t line) {
  const uint32_t set = hash_line(line);
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    TrackEntry &entry = tracked[set][way];
    if (entry.state != TRACK_EMPTY && entry.line == line) {
      entry.state = TRACK_EMPTY;
      return;
    }
  }
}

void adjust_utility(const TrackEntry &entry, int amount) {
  if (entry.owner >= IP_ENTRIES) return;
  IpEntry &owner = ip_table[entry.owner];
  if (!owner.valid || owner.generation != entry.generation) return;
  int value = static_cast<int>(owner.utility) + amount;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  owner.utility = static_cast<int8_t>(value);
}

void remember(uint64_t line, uint16_t owner, uint8_t generation) {
  const uint32_t set = hash_line(line);
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    TrackEntry &entry = tracked[set][way];
    if (entry.state != TRACK_EMPTY && entry.line == line) {
      entry.owner = owner;
      entry.generation = generation;
      entry.state = TRACK_PENDING;
      return;
    }
  }
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    TrackEntry &entry = tracked[set][way];
    if (entry.state == TRACK_EMPTY) {
      entry = TrackEntry{line, owner, generation, TRACK_PENDING};
      return;
    }
  }
  const uint32_t way = replacement[set]++ % TRACK_WAYS;
  tracked[set][way] = TrackEntry{line, owner, generation, TRACK_PENDING};
}

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t &target) {
  const int64_t offset = static_cast<int64_t>(stride) * distance;
  if (offset > 0) {
    const uint64_t amount = static_cast<uint64_t>(offset);
    if (line > UINT64_MAX - amount) return false;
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

  const int used_way = find_tracked(line);
  if (used_way >= 0) {
    const uint32_t set = hash_line(line);
    const TrackEntry old = tracked[set][used_way];
    if (useful_prefetch) adjust_utility(old, 2);
    tracked[set][used_way].state = TRACK_EMPTY;
  }

  const uint32_t slot = hash_ip(ip);
  IpEntry &entry = ip_table[slot];
  if (!entry.valid || entry.tag != ip) {
    uint8_t next_generation = static_cast<uint8_t>(entry.generation + 1);
    if (next_generation == 0) next_generation = 1;
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.utility = 0;
    entry.confidence = 0;
    entry.generation = next_generation;
    entry.valid = 1;
    return;
  }

  int32_t observed_stride = 0;
  if (line > entry.last_line) {
    const uint64_t delta = line - entry.last_line;
    if (delta <= 0x7fffffffULL) observed_stride = static_cast<int32_t>(delta);
  } else if (line < entry.last_line) {
    const uint64_t delta = entry.last_line - line;
    if (delta <= 0x7fffffffULL) observed_stride = -static_cast<int32_t>(delta);
  }
  entry.last_line = line;

  if (observed_stride == 0) {
    entry.stride = 0;
    entry.confidence = 0;
    return;
  }

  if (observed_stride == entry.stride) {
    if (entry.confidence < 7) ++entry.confidence;
  } else {
    entry.stride = observed_stride;
    entry.confidence = 1;
  }
  if (entry.confidence < 2) return;

  int degree = 3;
  if (entry.confidence >= 5) degree = 6;
  else if (entry.confidence >= 3) degree = 4;
  if (entry.utility <= -7 && degree > 2) degree = 2;
  else if (entry.utility >= 6 && entry.confidence >= 4 && degree < 6) ++degree;

  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t target;
    if (!make_target(line, entry.stride, distance, target)) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember(target, static_cast<uint16_t>(slot), entry.generation);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int old_way = find_tracked(evicted_line);
    if (old_way >= 0) {
      const uint32_t old_set = hash_line(evicted_line);
      const TrackEntry old = tracked[old_set][old_way];
      if (old.state == TRACK_FILLED) adjust_utility(old, -1);
      tracked[old_set][old_way].state = TRACK_EMPTY;
    }
  }

  if (prefetch) {
    const uint64_t line = addr >> 6;
    const int way_index = find_tracked(line);
    if (way_index >= 0) {
      const uint32_t set_index = hash_line(line);
      if (tracked[set_index][way_index].state == TRACK_PENDING)
        tracked[set_index][way_index].state = TRACK_FILLED;
    }
  }
}