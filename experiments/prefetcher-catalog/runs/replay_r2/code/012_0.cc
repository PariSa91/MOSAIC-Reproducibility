#include "pf_api.h"

namespace {
constexpr uint32_t IP_ENTRIES = 1024;
constexpr uint32_t TRACK_ENTRIES = 512;
enum : uint8_t { TRACK_EMPTY = 0, TRACK_PENDING = 1, TRACK_FILLED = 2 };

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  uint8_t cookie;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint8_t cookie;
  uint8_t state;
  uint32_t reserved;
};

static_assert(sizeof(IpEntry) == 24, "Unexpected IP table size");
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
  const uint32_t index = hash_line(line);
  return tracked[index].state != TRACK_EMPTY && tracked[index].line == line
             ? static_cast<int>(index)
             : -1;
}

void adjust_utility(const TrackEntry &t, int amount) {
  if (t.owner >= IP_ENTRIES) return;
  IpEntry &e = ip_table[t.owner];
  if (!e.valid || e.cookie != t.cookie) return;
  int value = static_cast<int>(e.utility) + amount;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  e.utility = static_cast<int8_t>(value);
}

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t &target) {
  const int64_t offset = static_cast<int64_t>(stride) * distance;
  if (offset >= 0) {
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

void remember(uint64_t line, uint16_t owner, uint8_t cookie) {
  const uint32_t index = hash_line(line);
  tracked[index] = TrackEntry{line, owner, cookie, TRACK_PENDING, 0};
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
    tracked[demand_index].state = TRACK_EMPTY;
  }

  const uint32_t slot = hash_ip(ip);
  IpEntry &e = ip_table[slot];
  if (!e.valid || e.tag != ip) {
    uint8_t next_cookie = static_cast<uint8_t>(e.cookie + 1);
    if (next_cookie == 0) next_cookie = 1;
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.cookie = next_cookie;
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

  int degree = 3;
  if (e.utility <= -5) degree = 1;
  else if (e.utility <= -2) degree = 2;

  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t target;
    if (!make_target(line, e.stride, distance, target)) break;

    // Permit a physical page crossing only when the stride has been observed
    // consistently for more than the minimum confirmation period.
    if ((target >> 6) != (line >> 6) && e.confidence < 4) break;
    if (find_tracked(target) >= 0) continue;
    if (prefetch_line(target << 6, 1) == 0) break;
    remember(target, static_cast<uint16_t>(slot), e.cookie);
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
      tracked[old_index].state = TRACK_EMPTY;
    }
  }

  if (prefetch) {
    const int index = find_tracked(addr >> 6);
    if (index >= 0 && tracked[index].state == TRACK_PENDING)
      tracked[index].state = TRACK_FILLED;
  }
}