#include "pf_api.h"

namespace {
constexpr int IP_ENTRIES = 512;
constexpr int TRACK_ENTRIES = 1024;
constexpr uint8_t TRACK_EMPTY = 0;
constexpr uint8_t TRACK_TOMBSTONE = 1;
constexpr uint8_t TRACK_PENDING = 2;
constexpr uint8_t TRACK_FILLED_UNUSED = 3;
constexpr uint8_t TRACK_FILLED_USED = 4;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  uint8_t valid;
};

// The 16-byte tracking entry associates a prefetched line with its issuing PC
// entry, allowing feedback to adjust that PC's degree.
struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t owner_cookie;
  uint8_t state;
};

IpEntry ip_table[IP_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];
uint32_t replacement_cursor;

uint32_t track_hash(uint64_t line) {
  line ^= line >> 29;
  line *= 0x9E3779B97F4A7C15ULL;
  line ^= line >> 32;
  return static_cast<uint32_t>(line) & (TRACK_ENTRIES - 1);
}

int find_tracked(uint64_t line) {
  uint32_t pos = track_hash(line);
  for (int n = 0; n < TRACK_ENTRIES; ++n) {
    const TrackEntry &e = tracked[pos];
    if (e.state == TRACK_EMPTY) return -1;
    if (e.state != TRACK_TOMBSTONE && e.line == line) return static_cast<int>(pos);
    pos = (pos + 1) & (TRACK_ENTRIES - 1);
  }
  return -1;
}

int insert_tracked(uint64_t line, uint16_t owner, uint16_t cookie) {
  uint32_t pos = track_hash(line);
  int first_tombstone = -1;
  for (int n = 0; n < TRACK_ENTRIES; ++n) {
    TrackEntry &e = tracked[pos];
    if (e.state == TRACK_EMPTY) {
      int dst = first_tombstone >= 0 ? first_tombstone : static_cast<int>(pos);
      tracked[dst] = TrackEntry{line, owner, cookie, TRACK_PENDING};
      return dst;
    }
    if (e.state == TRACK_TOMBSTONE && first_tombstone < 0)
      first_tombstone = static_cast<int>(pos);
    else if (e.state != TRACK_TOMBSTONE && e.line == line)
      return static_cast<int>(pos);
    pos = (pos + 1) & (TRACK_ENTRIES - 1);
  }
  if (first_tombstone >= 0) {
    tracked[first_tombstone] = TrackEntry{line, owner, cookie, TRACK_PENDING};
    return first_tombstone;
  }
  // Bounded replacement when the tracking table is completely occupied.
  int dst = static_cast<int>(replacement_cursor++ & (TRACK_ENTRIES - 1));
  tracked[dst] = TrackEntry{line, owner, cookie, TRACK_PENDING};
  return dst;
}

void remove_tracked(uint64_t line) {
  int idx = find_tracked(line);
  if (idx >= 0) tracked[idx].state = TRACK_TOMBSTONE;
}

void adjust_utility(const TrackEntry &t, int amount) {
  if (t.owner >= IP_ENTRIES) return;
  IpEntry &e = ip_table[t.owner];
  if (!e.valid || static_cast<uint16_t>(e.tag) != t.owner_cookie) return;
  int value = static_cast<int>(e.utility) + amount;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  e.utility = static_cast<int8_t>(value);
}
}

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(tracked, 0, sizeof(tracked));
  replacement_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    int idx = find_tracked(line);
    if (idx >= 0) {
      TrackEntry &t = tracked[idx];
      if (t.state != TRACK_FILLED_USED) {
        adjust_utility(t, 2);
        t.state = TRACK_FILLED_USED;
      }
    }
  }

  const uint32_t slot = static_cast<uint32_t>(ip) & (IP_ENTRIES - 1);
  IpEntry &e = ip_table[slot];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.valid = 1;
    return;
  }

  int64_t delta = 0;
  if (line >= e.last_line) {
    uint64_t d = line - e.last_line;
    if (d <= static_cast<uint64_t>(INT32_MAX)) delta = static_cast<int64_t>(d);
    else delta = INT64_MAX;
  } else {
    uint64_t d = e.last_line - line;
    if (d <= static_cast<uint64_t>(INT32_MAX)) delta = -static_cast<int64_t>(d);
    else delta = INT64_MIN;
  }

  if (delta == 0 || delta > INT32_MAX || delta < INT32_MIN) {
    e.stride = 0;
    e.confidence = 0;
    e.last_line = line;
    return;
  }

  if (e.stride == static_cast<int32_t>(delta)) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.stride = static_cast<int32_t>(delta);
    e.confidence = 1;
  }
  e.last_line = line;

  if (e.confidence < 2) return;

  int degree = 3;
  if (e.utility <= -3) degree = 1;
  else if (e.utility <= -1) degree = 2;
  else if (e.utility >= 4) degree = 5;
  else if (e.utility >= 2) degree = 4;

  const int64_t stride = e.stride;
  const uint16_t owner_cookie = static_cast<uint16_t>(e.tag);
  for (int d = 1; d <= degree; ++d) {
    const int64_t offset = stride * d;
    uint64_t target;
    if (offset > 0) {
      if (line > UINT64_MAX - static_cast<uint64_t>(offset)) break;
      target = line + static_cast<uint64_t>(offset);
    } else {
      const uint64_t magnitude = static_cast<uint64_t>(-offset);
      if (line < magnitude) break;
      target = line - magnitude;
    }

    // Physical pages need not be adjacent, so do not predict across a page.
    if ((target >> 6) != (line >> 6)) break;
    if (find_tracked(target) >= 0) continue;

    if (prefetch_line(target << 6, 1) == 0) break;
    insert_tracked(target, static_cast<uint16_t>(slot), owner_cookie);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    int idx = find_tracked(old_line);
    if (idx >= 0) {
      TrackEntry old = tracked[idx];
      if (old.state == TRACK_FILLED_UNUSED) adjust_utility(old, -1);
      tracked[idx].state = TRACK_TOMBSTONE;
    }
  }

  if (prefetch) {
    const uint64_t line = addr >> 6;
    int idx = find_tracked(line);
    if (idx >= 0 && tracked[idx].state == TRACK_PENDING)
      tracked[idx].state = TRACK_FILLED_UNUSED;
  }
}