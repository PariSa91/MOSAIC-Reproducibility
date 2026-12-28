#include "pf_api.h"

namespace {
constexpr int TABLE_SIZE = 1024;
constexpr int TRACK_SIZE = 512;
constexpr int MAX_STRIDE_LINES = 256;

constexpr uint8_t VALID = 1u;
constexpr uint8_t CROSSED_BOUNDARY = 2u;
constexpr uint8_t CROSS_POSITIVE = 4u;

struct Entry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t useful_far;
  uint8_t evicted_far;
  uint8_t flags;
};

struct TrackEntry {
  uint64_t line;
  uint32_t owner_hash;
  uint16_t owner_index;
  uint8_t distance;
  uint8_t valid;
};

static_assert(sizeof(Entry) == 24, "unexpected Entry size");
static_assert(sizeof(TrackEntry) == 16, "unexpected TrackEntry size");
static_assert(TABLE_SIZE * sizeof(Entry) + TRACK_SIZE * sizeof(TrackEntry) <= 32768,
              "prefetcher metadata exceeds budget");

Entry table[TABLE_SIZE];
TrackEntry tracked[TRACK_SIZE];

uint32_t pc_hash(uint64_t ip) {
  return static_cast<uint32_t>(ip) ^ static_cast<uint32_t>(ip >> 32);
}

void adjust_counter(uint8_t &counter) {
  if (counter != 255) ++counter;
}

bool find_tracked(uint64_t line, int &slot) {
  const int index = static_cast<int>(line % TRACK_SIZE);
  TrackEntry &t = tracked[index];
  if (t.valid && t.line == line) {
    slot = index;
    return true;
  }
  return false;
}

void resolve_tracked(uint64_t line, bool useful) {
  int slot = 0;
  if (!find_tracked(line, slot)) return;

  TrackEntry &t = tracked[slot];
  if (t.distance == 3 && t.owner_index < TABLE_SIZE) {
    Entry &owner = table[t.owner_index];
    if ((owner.flags & VALID) && pc_hash(owner.tag) == t.owner_hash) {
      uint8_t &count = useful ? owner.useful_far : owner.evicted_far;
      if (count >= 200) {
        owner.useful_far = static_cast<uint8_t>(owner.useful_far / 2);
        owner.evicted_far = static_cast<uint8_t>(owner.evicted_far / 2);
      }
      if (useful) adjust_counter(owner.useful_far);
      else adjust_counter(owner.evicted_far);
    }
  }
  t.valid = 0;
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
  resolve_tracked(line, useful_prefetch != 0);

  const int index = static_cast<int>(ip % TABLE_SIZE);
  Entry &entry = table[index];
  if (!(entry.flags & VALID) || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.useful_far = 0;
    entry.evicted_far = 0;
    entry.flags = VALID;
    return;
  }

  int32_t observed = 0;
  if (line > entry.last_line) {
    const uint64_t diff = line - entry.last_line;
    if (diff <= MAX_STRIDE_LINES) observed = static_cast<int32_t>(diff);
  } else if (line < entry.last_line) {
    const uint64_t diff = entry.last_line - line;
    if (diff <= MAX_STRIDE_LINES) observed = -static_cast<int32_t>(diff);
  }

  if (observed == 0) {
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.flags = VALID;
    return;
  }

  if (observed == entry.stride) {
    if (entry.confidence < 7) ++entry.confidence;
    if ((line >> 6) != (entry.last_line >> 6)) {
      entry.flags |= CROSSED_BOUNDARY;
      if (observed > 0) entry.flags |= CROSS_POSITIVE;
      else entry.flags &= static_cast<uint8_t>(~CROSS_POSITIVE);
    }
  } else {
    entry.stride = observed;
    entry.confidence = 1;
    entry.flags = VALID;
  }
  entry.last_line = line;

  if (entry.confidence < 2) return;

  int degree = 3;
  if (entry.evicted_far >= 2 &&
      entry.evicted_far >= static_cast<uint8_t>(entry.useful_far + (entry.useful_far < 253 ? 2 : 0))) {
    degree = 2;
  } else if (entry.confidence >= 4 && entry.useful_far >= 3 &&
             entry.useful_far > entry.evicted_far) {
    degree = 4;
  }

  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t target = 0;
    if (!make_target(line, entry.stride, distance, target)) break;

    if ((target >> 6) != (line >> 6)) {
      const bool direction_matches = (entry.stride > 0) == ((entry.flags & CROSS_POSITIVE) != 0);
      if (!(entry.flags & CROSSED_BOUNDARY) || !direction_matches) break;
    }

    int tracked_slot = 0;
    if (distance <= 3 && find_tracked(target, tracked_slot)) continue;

    const int fill_l1 = (distance <= 3) ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) != 0 && fill_l1) {
      TrackEntry &t = tracked[target % TRACK_SIZE];
      t.line = target;
      t.owner_hash = pc_hash(ip);
      t.owner_index = static_cast<uint16_t>(index);
      t.distance = static_cast<uint8_t>(distance);
      t.valid = 1;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve_tracked(evicted_addr >> 6, false);
}