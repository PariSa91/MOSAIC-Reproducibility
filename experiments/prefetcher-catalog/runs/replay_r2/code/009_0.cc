#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 512;
constexpr uint32_t TRACK_SETS = 128;
constexpr uint32_t TRACK_WAYS = 4;
constexpr uint8_t TRACK_EMPTY = 0;
constexpr uint8_t TRACK_PENDING = 1;
constexpr uint8_t TRACK_FILLED = 2;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t last_delta;
  int32_t older_delta;
  uint8_t stable_confidence;
  uint8_t alternating_confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint8_t state;
};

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
    if (tracked[set][way].state != TRACK_EMPTY &&
        tracked[set][way].line == line)
      return static_cast<int>(way);
  }
  return -1;
}

void forget_tracked(uint64_t line) {
  const uint32_t set = hash_line(line);
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    if (tracked[set][way].state != TRACK_EMPTY &&
        tracked[set][way].line == line) {
      tracked[set][way].state = TRACK_EMPTY;
      return;
    }
  }
}

void remember_tracked(uint64_t line) {
  const uint32_t set = hash_line(line);
  for (uint32_t way = 0; way < TRACK_WAYS; ++way) {
    if (tracked[set][way].state == TRACK_EMPTY) {
      tracked[set][way].line = line;
      tracked[set][way].state = TRACK_PENDING;
      return;
    }
  }
  const uint32_t way = replacement[set]++ % TRACK_WAYS;
  tracked[set][way].line = line;
  tracked[set][way].state = TRACK_PENDING;
}

bool add_delta(uint64_t line, int32_t delta, uint64_t &target) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint32_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}

void issue_predictions(uint64_t line, const int32_t deltas[2], bool alternating) {
  uint64_t target = line;
  for (int distance = 0; distance < 3; ++distance) {
    const int32_t delta = alternating ? deltas[distance & 1] : deltas[0];
    if (delta == 0 || !add_delta(target, delta, target)) break;
    // Do not infer adjacency between distinct physical 4 KiB pages.
    if ((target >> 6) != (line >> 6)) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember_tracked(target);
  }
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
  (void)useful_prefetch;
  (void)type;
  const uint64_t line = addr >> 6;

  // A demand consumes any matching outstanding or resident-prefetch record.
  forget_tracked(line);

  const uint32_t slot = hash_ip(ip);
  IpEntry &entry = ip_table[slot];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.last_delta = 0;
    entry.older_delta = 0;
    entry.stable_confidence = 0;
    entry.alternating_confidence = 0;
    entry.valid = 1;
    return;
  }

  int32_t delta = 0;
  if (line > entry.last_line) {
    const uint64_t distance = line - entry.last_line;
    if (distance <= 0x7fffffffULL) delta = static_cast<int32_t>(distance);
  } else if (line < entry.last_line) {
    const uint64_t distance = entry.last_line - line;
    if (distance <= 0x7fffffffULL) delta = -static_cast<int32_t>(distance);
  }
  entry.last_line = line;

  if (delta == 0) {
    entry.last_delta = 0;
    entry.older_delta = 0;
    entry.stable_confidence = 0;
    entry.alternating_confidence = 0;
    return;
  }

  if (delta == entry.last_delta) {
    if (entry.stable_confidence < 7) ++entry.stable_confidence;
    entry.alternating_confidence = 0;
  } else {
    entry.stable_confidence = 1;
    if (entry.older_delta != 0 && delta == entry.older_delta) {
      if (entry.alternating_confidence < 7) ++entry.alternating_confidence;
    } else {
      entry.alternating_confidence = 0;
    }
  }
  entry.older_delta = entry.last_delta;
  entry.last_delta = delta;

  if (entry.alternating_confidence >= 2 && entry.older_delta != 0) {
    const int32_t next_deltas[2] = {entry.older_delta, entry.last_delta};
    issue_predictions(line, next_deltas, true);
  } else if (entry.stable_confidence >= 2) {
    const int32_t next_deltas[2] = {entry.last_delta, entry.last_delta};
    issue_predictions(line, next_deltas, false);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) forget_tracked(evicted_addr >> 6);
  if (prefetch) {
    const uint64_t line = addr >> 6;
    const uint32_t set_index = hash_line(line);
    for (uint32_t w = 0; w < TRACK_WAYS; ++w) {
      if (tracked[set_index][w].state == TRACK_PENDING &&
          tracked[set_index][w].line == line) {
        tracked[set_index][w].state = TRACK_FILLED;
        break;
      }
    }
  }
}