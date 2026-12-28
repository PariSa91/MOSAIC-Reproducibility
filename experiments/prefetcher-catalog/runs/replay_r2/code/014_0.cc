#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 512;
constexpr uint32_t TRACK_ENTRIES = 1024;
enum : uint8_t { TRACK_EMPTY = 0, TRACK_TOMBSTONE = 1, TRACK_PENDING = 2, TRACK_FILLED = 3 };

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
static_assert(sizeof(TrackEntry) == 16, "Unexpected tracking table size");
static_assert(IP_ENTRIES * sizeof(IpEntry) + TRACK_ENTRIES * sizeof(TrackEntry) <= 32768,
              "Metadata budget exceeded");

IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];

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
  return static_cast<uint32_t>(line) & (TRACK_ENTRIES - 1);
}

int find_tracked(uint64_t line) {
  uint32_t pos = hash_line(line);
  for (uint32_t n = 0; n < TRACK_ENTRIES; ++n) {
    const TrackEntry &entry = tracked[pos];
    if (entry.state == TRACK_EMPTY) return -1;
    if (entry.state != TRACK_TOMBSTONE && entry.line == line)
      return static_cast<int>(pos);
    pos = (pos + 1) & (TRACK_ENTRIES - 1);
  }
  return -1;
}

void erase_tracked(uint32_t index) {
  tracked[index].state = TRACK_TOMBSTONE;
}

bool remember_tracked(uint64_t line, uint16_t owner, uint16_t generation) {
  uint32_t pos = hash_line(line);
  int first_tombstone = -1;
  for (uint32_t n = 0; n < TRACK_ENTRIES; ++n) {
    TrackEntry &entry = tracked[pos];
    if (entry.state == TRACK_EMPTY) {
      const uint32_t dst = first_tombstone >= 0
                               ? static_cast<uint32_t>(first_tombstone)
                               : pos;
      tracked[dst] = TrackEntry{line, owner, generation, TRACK_PENDING};
      return true;
    }
    if (entry.state == TRACK_TOMBSTONE) {
      if (first_tombstone < 0) first_tombstone = static_cast<int>(pos);
    } else if (entry.line == line) {
      return false;
    }
    pos = (pos + 1) & (TRACK_ENTRIES - 1);
  }
  if (first_tombstone >= 0) {
    tracked[static_cast<uint32_t>(first_tombstone)] =
        TrackEntry{line, owner, generation, TRACK_PENDING};
    return true;
  }
  return false;
}

void adjust_utility(const TrackEntry &track, int amount) {
  if (track.owner >= IP_ENTRIES) return;
  IpEntry &entry = ip_table[track.owner];
  if (!entry.valid || entry.generation != track.generation) return;
  int value = static_cast<int>(entry.utility) + amount;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  entry.utility = static_cast<int8_t>(value);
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
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  const int demand_index = find_tracked(line);
  if (demand_index >= 0) {
    const TrackEntry old = tracked[demand_index];
    if (useful_prefetch) adjust_utility(old, 2);
    erase_tracked(static_cast<uint32_t>(demand_index));
  }

  const uint32_t slot = hash_ip(ip);
  IpEntry &entry = ip_table[slot];
  if (!entry.valid || entry.tag != ip) {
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

  // Retain the reference lookahead unless feedback is persistently negative.
  int degree = 3;
  if (entry.utility <= -5) degree = 1;
  else if (entry.utility <= -2) degree = 2;
  else if (entry.utility >= 6 && entry.confidence >= 4) degree = 4;

  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t target;
    if (!make_target(line, entry.stride, distance, target)) break;
    // Physical neighboring pages are not assumed to be contiguous.
    if ((target >> 6) != (line >> 6)) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember_tracked(target, static_cast<uint16_t>(slot), entry.generation);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int old_index = find_tracked(evicted_addr >> 6);
    if (old_index >= 0) {
      const TrackEntry old = tracked[old_index];
      if (old.state == TRACK_FILLED) adjust_utility(old, -1);
      erase_tracked(static_cast<uint32_t>(old_index));
    }
  }

  const int index = find_tracked(addr >> 6);
  if (index >= 0) {
    if (prefetch && tracked[index].state == TRACK_PENDING) {
      tracked[index].state = TRACK_FILLED;
    } else if (!prefetch) {
      // A demand fill superseded an outstanding prediction for this line.
      erase_tracked(static_cast<uint32_t>(index));
    }
  }
}