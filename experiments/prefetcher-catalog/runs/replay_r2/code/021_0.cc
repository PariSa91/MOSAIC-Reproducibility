#include "pf_api.h"

namespace {
constexpr uint32_t IP_SETS = 128;
constexpr uint32_t IP_WAYS = 4;
constexpr uint32_t TRACK_SETS = 128;
constexpr uint32_t TRACK_WAYS = 4;
enum : uint8_t { TRACK_EMPTY = 0, TRACK_PENDING = 1, TRACK_FILLED = 2, TRACK_USED = 3 };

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

IpEntry ip_table[IP_SETS][IP_WAYS];
TrackEntry tracked[TRACK_SETS][TRACK_WAYS];
uint8_t ip_replacement[IP_SETS];
uint8_t track_replacement[TRACK_SETS];

static_assert(sizeof(IpEntry) * IP_SETS * IP_WAYS +
              sizeof(TrackEntry) * TRACK_SETS * TRACK_WAYS < 32768,
              "Metadata budget exceeded");

uint32_t hash_ip(uint64_t x) {
  x ^= x >> 17;
  x *= 0x9E3779B97F4A7C15ULL;
  x ^= x >> 29;
  return static_cast<uint32_t>(x) & (IP_SETS - 1);
}

uint32_t hash_line(uint64_t x) {
  x ^= x >> 29;
  x *= 0x9E3779B97F4A7C15ULL;
  x ^= x >> 32;
  return static_cast<uint32_t>(x) & (TRACK_SETS - 1);
}

int find_ip(uint64_t ip, uint32_t set) {
  for (uint32_t way = 0; way < IP_WAYS; ++way)
    if (ip_table[set][way].valid && ip_table[set][way].tag == ip)
      return static_cast<int>(way);
  return -1;
}

int find_tracked(uint64_t line) {
  const uint32_t set = hash_line(line);
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    const TrackEntry &entry = tracked[set][way];
    if (entry.state != TRACK_EMPTY && entry.line == line)
      return static_cast<int>(set * TRACK_WAYS + way);
  }
  return -1;
}

TrackEntry &tracked_at(int index) {
  return tracked[static_cast<uint32_t>(index) / TRACK_WAYS]
                 [static_cast<uint32_t>(index) % TRACK_WAYS];
}

void adjust_utility(const TrackEntry &entry, int amount) {
  if (entry.owner >= IP_SETS * IP_WAYS) return;
  IpEntry &owner = ip_table[entry.owner / IP_WAYS][entry.owner % IP_WAYS];
  if (!owner.valid || owner.generation != entry.generation) return;
  int value = static_cast<int>(owner.utility) + amount;
  if (value > 12) value = 12;
  if (value < -8) value = -8;
  owner.utility = static_cast<int8_t>(value);
}

void remember_l1(uint64_t line, uint16_t owner, uint16_t generation) {
  const uint32_t set = hash_line(line);
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    TrackEntry &entry = tracked[set][way];
    if (entry.state != TRACK_EMPTY && entry.line == line) return;
  }

  uint32_t way = track_replacement[set]++ % TRACK_WAYS;
  for (uint32_t n = 0; n < TRACK_WAYS; ++n) {
    const uint32_t candidate = (way + n) % TRACK_WAYS;
    if (tracked[set][candidate].state == TRACK_EMPTY) {
      way = candidate;
      break;
    }
  }
  tracked[set][way] = TrackEntry{line, owner, generation, TRACK_PENDING};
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
  memset(ip_replacement, 0, sizeof(ip_replacement));
  memset(track_replacement, 0, sizeof(track_replacement));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  const int tracked_index = find_tracked(line);
  if (tracked_index >= 0) {
    TrackEntry &entry = tracked_at(tracked_index);
    if (useful_prefetch && entry.state != TRACK_USED)
      adjust_utility(entry, 2);
    entry.state = TRACK_USED;
  }

  const uint32_t set = hash_ip(ip);
  int way = find_ip(ip, set);
  if (way < 0) {
    way = ip_replacement[set]++ % IP_WAYS;
    IpEntry &entry = ip_table[set][way];
    uint16_t generation = static_cast<uint16_t>(entry.generation + 1);
    if (generation == 0) generation = 1;
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.utility = 0;
    entry.confidence = 0;
    entry.generation = generation;
    entry.valid = 1;
    return;
  }

  IpEntry &entry = ip_table[set][way];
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

  const uint16_t owner = static_cast<uint16_t>(set * IP_WAYS + way);
  for (int distance = 1; distance <= 3; ++distance) {
    uint64_t target;
    if (!make_target(line, entry.stride, distance, target)) break;
    if ((target >> 6) != (line >> 6)) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember_l1(target, owner, entry.generation);
  }

  // Farther, positive-feedback predictions go to L2 to avoid L1 pollution.
  if (entry.confidence >= 4 && entry.utility >= 2) {
    int far_degree = entry.utility >= 6 ? 5 : 4;
    for (int distance = 4; distance <= far_degree; ++distance) {
      uint64_t target;
      if (!make_target(line, entry.stride, distance, target)) break;
      if ((target >> 6) != (line >> 6)) break;
      if (prefetch_line(target << 6, 0) == 0) break;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int old_index = find_tracked(evicted_addr >> 6);
    if (old_index >= 0) {
      TrackEntry old = tracked_at(old_index);
      if (old.state == TRACK_FILLED) adjust_utility(old, -1);
      tracked_at(old_index).state = TRACK_EMPTY;
    }
  }

  const int index = find_tracked(addr >> 6);
  if (index >= 0) {
    TrackEntry &entry = tracked_at(index);
    if (prefetch && entry.state == TRACK_PENDING)
      entry.state = TRACK_FILLED;
    else if (!prefetch && entry.state == TRACK_PENDING)
      entry.state = TRACK_USED;
  }
}