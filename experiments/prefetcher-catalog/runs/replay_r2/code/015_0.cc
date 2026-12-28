#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 512;
constexpr uint32_t TRACK_SETS = 512;
constexpr uint32_t TRACK_WAYS = 2;
constexpr uint32_t TRACK_TTL = 8192;

enum : uint8_t { TRACK_EMPTY = 0, TRACK_PENDING = 1, TRACK_FILLED = 2 };

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t state;
};

static_assert(sizeof(IpEntry) == 24, "Unexpected IP table size");
static_assert(sizeof(TrackEntry) == 16, "Unexpected tracking entry size");
static_assert(IP_ENTRIES * sizeof(IpEntry) +
                  TRACK_SETS * TRACK_WAYS * sizeof(TrackEntry) <= 32768,
              "Metadata budget exceeded");

IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_SETS][TRACK_WAYS];
uint32_t access_clock;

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

bool expired(const TrackEntry &entry) {
  return entry.state != TRACK_EMPTY &&
         static_cast<uint32_t>(access_clock - entry.stamp) > TRACK_TTL;
}

int find_tracked(uint64_t line) {
  TrackEntry *set = tracked[hash_line(line)];
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    TrackEntry &entry = set[way];
    if (expired(entry)) entry.state = TRACK_EMPTY;
    if (entry.state != TRACK_EMPTY && entry.line == line)
      return static_cast<int>(way);
  }
  return -1;
}

void erase_tracked(uint64_t line) {
  TrackEntry *set = tracked[hash_line(line)];
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    TrackEntry &entry = set[way];
    if (entry.state != TRACK_EMPTY && entry.line == line)
      entry.state = TRACK_EMPTY;
  }
}

void remember_prefetch(uint64_t line) {
  TrackEntry *set = tracked[hash_line(line)];
  int destination = -1;
  uint32_t oldest_age = 0;

  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    TrackEntry &entry = set[way];
    if (expired(entry)) entry.state = TRACK_EMPTY;
    if (entry.state == TRACK_EMPTY) {
      destination = static_cast<int>(way);
      break;
    }
    const uint32_t age = static_cast<uint32_t>(access_clock - entry.stamp);
    if (destination < 0 || age > oldest_age) {
      destination = static_cast<int>(way);
      oldest_age = age;
    }
  }

  TrackEntry &entry = set[destination];
  entry.line = line;
  entry.stamp = access_clock;
  entry.state = TRACK_PENDING;
}

bool make_target(uint64_t line, int32_t stride, int distance,
                 uint64_t &target) {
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
  access_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;
  ++access_clock;

  const uint64_t line = addr >> 6;
  // Demand use ends duplicate suppression for this line.
  erase_tracked(line);

  const uint32_t slot = hash_ip(ip);
  IpEntry &entry = ip_table[slot];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.valid = 1;
    return;
  }

  int32_t observed_stride = 0;
  if (line > entry.last_line) {
    const uint64_t delta = line - entry.last_line;
    if (delta <= 0x7fffffffULL)
      observed_stride = static_cast<int32_t>(delta);
  } else if (line < entry.last_line) {
    const uint64_t delta = entry.last_line - line;
    if (delta <= 0x7fffffffULL)
      observed_stride = -static_cast<int32_t>(delta);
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

  // Retain the reference lookahead; extend only after a stable run.
  const int degree = entry.confidence >= 5 ? 4 : 3;
  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t target;
    if (!make_target(line, entry.stride, distance, target)) break;
    // Do not assume adjacent physical pages are contiguous.
    if ((target >> 6) != (line >> 6)) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember_prefetch(target);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0)
    erase_tracked(evicted_addr >> 6);

  if (prefetch) {
    const uint64_t line = addr >> 6;
    const int way_index = find_tracked(line);
    if (way_index >= 0) {
      TrackEntry &entry = tracked[hash_line(line)][way_index];
      entry.state = TRACK_FILLED;
      entry.stamp = access_clock;
    }
  }
}