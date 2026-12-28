#include "pf_api.h"

namespace {
constexpr int TABLE_SIZE = 512;
constexpr int TRACK_SETS = 256;
constexpr int TRACK_WAYS = 4;
constexpr int TRACK_SIZE = TRACK_SETS * TRACK_WAYS;
constexpr int MAX_STRIDE_LINES = 4096;
constexpr uint8_t VALID = 1u;
constexpr uint8_t CROSSED_PAGE = 2u;

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t score[4];
  uint8_t confidence;
  uint8_t flags;
  uint8_t probe;
};

struct TrackEntry {
  uint64_t line;
  uint32_t owner_hash;
  uint16_t owner_index;
  uint8_t distance;
  uint8_t valid;
};

static_assert(sizeof(Entry) == 32, "unexpected Entry size");
static_assert(sizeof(TrackEntry) == 16, "unexpected TrackEntry size");
static_assert(TABLE_SIZE * sizeof(Entry) + TRACK_SIZE * sizeof(TrackEntry) <= 32768,
              "prefetcher metadata exceeds budget");

Entry table[TABLE_SIZE];
TrackEntry tracked[TRACK_SIZE];

uint32_t pc_hash(uint64_t ip) {
  return static_cast<uint32_t>(ip) ^ static_cast<uint32_t>(ip >> 32);
}

uint32_t line_hash(uint64_t line) {
  line ^= line >> 29;
  line *= UINT64_C(0x9e3779b97f4a7c15);
  line ^= line >> 32;
  return static_cast<uint32_t>(line);
}

int track_base(uint64_t line) {
  return static_cast<int>(line_hash(line) % TRACK_SETS) * TRACK_WAYS;
}

int find_tracked(uint64_t line) {
  const int base = track_base(line);
  for (int way = 0; way < TRACK_WAYS; ++way) {
    const int slot = base + way;
    if (tracked[slot].valid && tracked[slot].line == line) return slot;
  }
  return -1;
}

void update_score(Entry &entry, uint8_t distance, bool useful) {
  if (distance < 1 || distance > 3) return;
  int value = static_cast<int>(entry.score[distance - 1]);
  value += useful ? 1 : -1;
  if (value > 7) value = 7;
  if (value < -7) value = -7;
  entry.score[distance - 1] = static_cast<int8_t>(value);
}

void resolve_tracked(uint64_t line, int outcome) {
  const int slot = find_tracked(line);
  if (slot < 0) return;

  TrackEntry &t = tracked[slot];
  if (outcome != 0 && t.distance <= 3 && t.owner_index < TABLE_SIZE) {
    Entry &owner = table[t.owner_index];
    if ((owner.flags & VALID) && pc_hash(owner.tag) == t.owner_hash)
      update_score(owner, t.distance, outcome > 0);
  }
  t.valid = 0;
}

void remember_tracked(uint64_t line, int owner_index, uint64_t owner_ip, uint8_t distance) {
  const int base = track_base(line);
  int slot = -1;
  for (int way = 0; way < TRACK_WAYS; ++way) {
    const int candidate = base + way;
    if (tracked[candidate].valid && tracked[candidate].line == line) return;
    if (!tracked[candidate].valid && slot < 0) slot = candidate;
  }
  if (slot < 0) slot = base + (line_hash(line) % TRACK_WAYS);

  TrackEntry &t = tracked[slot];
  t.line = line;
  t.owner_hash = pc_hash(owner_ip);
  t.owner_index = static_cast<uint16_t>(owner_index);
  t.distance = distance;
  t.valid = 1;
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
  return target <= (UINT64_MAX >> 6);
}
}

void pf_init() {
  memset(table, 0, sizeof(table));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  // A demand access resolves a tracked request; only a useful-prefetch hit
  // improves its score. Other demand accesses clear redundant/stale tracking.
  resolve_tracked(line, useful_prefetch ? 1 : 0);

  const int index = static_cast<int>(ip % TABLE_SIZE);
  Entry &entry = table[index];
  if (!(entry.flags & VALID) || entry.tag != ip) {
    memset(&entry, 0, sizeof(entry));
    entry.tag = ip;
    entry.last_line = line;
    entry.flags = VALID;
    return;
  }

  if (line == entry.last_line) return;

  int32_t observed = 0;
  if (line > entry.last_line) {
    const uint64_t diff = line - entry.last_line;
    if (diff <= MAX_STRIDE_LINES) observed = static_cast<int32_t>(diff);
  } else {
    const uint64_t diff = entry.last_line - line;
    if (diff <= MAX_STRIDE_LINES) observed = -static_cast<int32_t>(diff);
  }

  entry.last_line = line;
  if (observed == 0) {
    // A very large jump invalidates the old stream rather than preserving a
    // potentially misleading stride.
    entry.stride = 0;
    entry.confidence = 0;
    entry.flags = VALID;
    return;
  }

  if (observed == entry.stride) {
    if (entry.confidence < 7) ++entry.confidence;
    if ((line >> 6) != ((line - static_cast<int64_t>(observed)) >> 6))
      entry.flags |= CROSSED_PAGE;
  } else {
    entry.stride = observed;
    entry.confidence = 1;
    entry.flags = VALID;
  }

  if (entry.confidence < 2) return;

  const bool third_is_unreliable = entry.score[2] <= -4;
  bool probe_third = false;
  if (third_is_unreliable) {
    ++entry.probe;
    probe_third = (entry.probe & 15u) == 0;
  }
  const bool add_l2_lookahead = entry.confidence >= 3 && entry.score[2] >= 2;

  for (int distance = 1; distance <= 4; ++distance) {
    if (distance == 3 && third_is_unreliable && !probe_third) continue;
    if (distance == 4 && !add_l2_lookahead) continue;

    uint64_t target = 0;
    if (!make_target(line, entry.stride, distance, target)) break;
    if ((target >> 6) != (line >> 6) && !(entry.flags & CROSSED_PAGE)) break;

    const int fill_l1 = distance <= 3 ? 1 : 0;
    if (fill_l1 && find_tracked(target) >= 0) continue;

    if (prefetch_line(target << 6, fill_l1) == 0) break;
    if (fill_l1) remember_tracked(target, index, ip, static_cast<uint8_t>(distance));
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve_tracked(evicted_addr >> 6, -1);
}