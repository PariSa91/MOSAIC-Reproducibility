#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 768;
constexpr int TRACK_ENTRIES = 512;
constexpr int MAX_ABS_STRIDE = 1024;
constexpr uint32_t PENDING_TTL = 2048;

enum TrackState : uint8_t {
  TRACK_VALID     = 1,
  TRACK_PENDING   = 2,
  TRACK_RESIDENT  = 4,
  TRACK_PREFETCH  = 8,
  TRACK_USED      = 16
};

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  int8_t utility;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_tag;
  uint32_t age;
  uint16_t owner_index;
  uint8_t state;
};

PcEntry pc_table[PC_ENTRIES];
TrackEntry track_table[TRACK_ENTRIES];
uint32_t operate_age;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

int pc_index(uint64_t ip) {
  return static_cast<int>(mix64(ip) % PC_ENTRIES);
}

int track_index(uint64_t line) {
  return static_cast<int>(mix64(line) % TRACK_ENTRIES);
}

void adjust_utility(uint16_t index, uint64_t owner_tag, int delta) {
  if (index >= PC_ENTRIES) return;
  PcEntry &owner = pc_table[index];
  if (!owner.valid || owner.tag != owner_tag) return;
  int value = static_cast<int>(owner.utility) + delta;
  if (value > 8) value = 8;
  if (value < -8) value = -8;
  owner.utility = static_cast<int8_t>(value);
}

int prediction_degree(const PcEntry &e) {
  if (e.utility <= -5) return 1;
  if (e.utility <= -2) return 2;
  if (e.utility >= 5) return 4;
  return 3;
}

void penalize_if_unused(const TrackEntry &entry) {
  if ((entry.state & (TRACK_PREFETCH | TRACK_USED)) == TRACK_PREFETCH)
    adjust_utility(entry.owner_index, entry.owner_tag, -1);
}

void install_track(uint64_t line, uint64_t owner_tag, int owner_index,
                   uint8_t state) {
  TrackEntry &entry = track_table[track_index(line)];
  if ((entry.state & TRACK_VALID) && entry.line != line)
    penalize_if_unused(entry);
  entry.line = line;
  entry.owner_tag = owner_tag;
  entry.owner_index = static_cast<uint16_t>(owner_index);
  entry.age = operate_age;
  entry.state = static_cast<uint8_t>(TRACK_VALID | state);
}

void issue_predictions(PcEntry &e, int owner_index, uint64_t line) {
  const int degree = prediction_degree(e);
  for (int d = 1; d <= degree; ++d) {
    const int64_t delta = static_cast<int64_t>(e.stride) * d;
    uint64_t target;
    if (delta >= 0) {
      const uint64_t amount = static_cast<uint64_t>(delta);
      if (line > UINT64_MAX - amount) break;
      target = line + amount;
    } else {
      const uint64_t amount = static_cast<uint64_t>(-delta);
      if (line < amount) break;
      target = line - amount;
    }

    // Physical pages need not be adjacent; do not predict across a 4 KiB page.
    if ((target >> 6) != (line >> 6)) break;

    TrackEntry &tracked = track_table[track_index(target)];
    if ((tracked.state & TRACK_VALID) && tracked.line == target) {
      if (tracked.state & TRACK_RESIDENT) continue;
      if ((tracked.state & TRACK_PENDING) &&
          static_cast<uint32_t>(operate_age - tracked.age) <= PENDING_TTL)
        continue;
      tracked.state = 0;
    }

    if (prefetch_line(target << 6, 1) == 0) break;
    install_track(target, e.tag, owner_index, TRACK_PENDING | TRACK_PREFETCH);
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(track_table, 0, sizeof(track_table));
  operate_age = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_age;
  const uint64_t line = addr >> 6;

  TrackEntry &accessed = track_table[track_index(line)];
  if ((accessed.state & TRACK_VALID) && accessed.line == line && useful_prefetch &&
      (accessed.state & TRACK_PREFETCH)) {
    if (!(accessed.state & TRACK_USED))
      adjust_utility(accessed.owner_index, accessed.owner_tag, 2);
    accessed.state = static_cast<uint8_t>((accessed.state | TRACK_USED | TRACK_RESIDENT) &
                                          ~TRACK_PENDING);
  }

  const int pi = pc_index(ip);
  PcEntry &e = pc_table[pi];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.utility = 0;
    e.confidence = 0;
    e.valid = 1;
    return;
  }

  const int64_t diff = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (diff == 0 || diff > MAX_ABS_STRIDE || diff < -MAX_ABS_STRIDE) {
    e.stride = 0;
    e.confidence = 0;
  } else {
    const int32_t stride = static_cast<int32_t>(diff);
    if (stride == e.stride) {
      if (e.confidence < 3) ++e.confidence;
    } else {
      e.stride = stride;
      e.confidence = 0;
    }
  }

  e.last_line = line;
  if (e.confidence >= 1 && e.stride != 0)
    issue_predictions(e, pi, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry &old = track_table[track_index(evicted_line)];
    if ((old.state & TRACK_VALID) && old.line == evicted_line) {
      penalize_if_unused(old);
      old.state = 0;
    }
  }

  const uint64_t line = addr >> 6;
  TrackEntry &incoming = track_table[track_index(line)];
  if ((incoming.state & TRACK_VALID) && incoming.line == line) {
    incoming.age = operate_age;
    if (prefetch) {
      incoming.state = static_cast<uint8_t>((incoming.state | TRACK_RESIDENT |
                                            TRACK_PREFETCH) & ~TRACK_PENDING);
    } else {
      // A demand fill makes any outstanding prefetch bookkeeping unnecessary.
      incoming.state = static_cast<uint8_t>(TRACK_VALID | TRACK_RESIDENT);
      incoming.owner_tag = 0;
      incoming.owner_index = 0;
    }
  } else {
    install_track(line, 0, 0, prefetch
        ? static_cast<uint8_t>(TRACK_RESIDENT | TRACK_PREFETCH)
        : static_cast<uint8_t>(TRACK_RESIDENT));
  }
}