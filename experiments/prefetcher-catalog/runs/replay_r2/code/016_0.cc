#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 512;
constexpr uint32_t TRACK_ENTRIES = 1024;

enum : uint8_t {
  TRACK_EMPTY = 0,
  TRACK_TOMBSTONE = 1,
  TRACK_PENDING = 2,
  TRACK_FILLED = 3,
  TRACK_DEMANDED_PENDING = 4
};

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
  uint8_t crossed_boundary;
};

struct TrackEntry {
  uint64_t line;
  uint8_t state;
};

static_assert(IP_ENTRIES * sizeof(IpEntry) + TRACK_ENTRIES * sizeof(TrackEntry) <= 32768,
              "Metadata budget exceeded");

IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];
uint32_t replacement_cursor;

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

void erase_tracked(int index) {
  if (index >= 0) tracked[index].state = TRACK_TOMBSTONE;
}

void remember(uint64_t line) {
  uint32_t pos = hash_line(line);
  int first_tombstone = -1;
  for (uint32_t n = 0; n < TRACK_ENTRIES; ++n) {
    TrackEntry &entry = tracked[pos];
    if (entry.state == TRACK_EMPTY) {
      const int dst = first_tombstone >= 0 ? first_tombstone : static_cast<int>(pos);
      tracked[dst] = TrackEntry{line, TRACK_PENDING};
      return;
    }
    if (entry.state == TRACK_TOMBSTONE) {
      if (first_tombstone < 0) first_tombstone = static_cast<int>(pos);
    } else if (entry.line == line) {
      return;
    }
    pos = (pos + 1) & (TRACK_ENTRIES - 1);
  }

  if (first_tombstone >= 0) {
    tracked[first_tombstone] = TrackEntry{line, TRACK_PENDING};
  } else {
    const uint32_t dst = replacement_cursor++ & (TRACK_ENTRIES - 1);
    tracked[dst] = TrackEntry{line, TRACK_PENDING};
  }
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
  replacement_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  // Keep a request suppressed if demand arrives before its accepted prefetch fills.
  const int used_index = find_tracked(line);
  if (used_index >= 0) {
    TrackEntry &entry = tracked[used_index];
    if (useful_prefetch || entry.state == TRACK_FILLED)
      erase_tracked(used_index);
    else
      entry.state = TRACK_DEMANDED_PENDING;
  }

  const uint32_t slot = hash_ip(ip);
  IpEntry &entry = ip_table[slot];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.crossed_boundary = 0;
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

  const bool crossed = (line >> 6) != (entry.last_line >> 6);
  entry.last_line = line;
  if (observed_stride == 0) {
    entry.stride = 0;
    entry.confidence = 0;
    entry.crossed_boundary = 0;
    return;
  }

  if (observed_stride == entry.stride) {
    if (entry.confidence < 7) ++entry.confidence;
    if (crossed) entry.crossed_boundary = 1;
  } else {
    entry.stride = observed_stride;
    entry.confidence = 1;
    entry.crossed_boundary = crossed ? 1 : 0;
  }
  if (entry.confidence < 2) return;

  for (int distance = 1; distance <= 3; ++distance) {
    uint64_t target;
    if (!make_target(line, entry.stride, distance, target)) break;
    if (!entry.crossed_boundary && (target >> 6) != (line >> 6)) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember(target);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0)
    erase_tracked(find_tracked(evicted_addr >> 6));

  if (prefetch) {
    const int index = find_tracked(addr >> 6);
    if (index >= 0) {
      if (tracked[index].state == TRACK_DEMANDED_PENDING)
        erase_tracked(index);
      else if (tracked[index].state == TRACK_PENDING)
        tracked[index].state = TRACK_FILLED;
    }
  }
}