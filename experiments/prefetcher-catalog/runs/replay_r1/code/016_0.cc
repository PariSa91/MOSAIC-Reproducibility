#include "pf_api.h"

namespace {
constexpr unsigned kPcCount = 512;
constexpr unsigned kTrackedSets = 128;
constexpr unsigned kTrackedWays = 4;
constexpr unsigned kRecentCount = 128;
constexpr int64_t kMaxStride = 4096;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int64_t stride;
  uint16_t generation;
  uint8_t confidence;
  uint8_t utility;
  uint8_t boundary_seen;
  uint8_t valid;
};

// state: 1 = accepted request, 2 = arrived in L1 unused, 3 = demand-used.
struct TrackedEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t owner;
  uint16_t generation;
  uint8_t state;
};

struct RecentEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t valid;
};

PcEntry pc_table[kPcCount];
TrackedEntry tracked[kTrackedSets][kTrackedWays];
RecentEntry recent[kRecentCount];
uint32_t operate_stamp;

unsigned pc_index(uint64_t ip) {
  return static_cast<unsigned>((ip ^ (ip >> 11) ^ (ip >> 23)) & (kPcCount - 1));
}

unsigned tracked_set(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 9) ^ (line >> 21)) &
                               (kTrackedSets - 1));
}

unsigned recent_index(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 13) ^ (line >> 27)) &
                               (kRecentCount - 1));
}

void adjust_utility(unsigned index, uint16_t generation, int delta) {
  PcEntry& e = pc_table[index];
  if (!e.valid || e.generation != generation) return;
  int value = static_cast<int>(e.utility) + delta;
  if (value < 0) value = 0;
  if (value > 15) value = 15;
  e.utility = static_cast<uint8_t>(value);
}

TrackedEntry* find_tracked(uint64_t line) {
  const unsigned set = tracked_set(line);
  for (unsigned way = 0; way < kTrackedWays; ++way) {
    TrackedEntry& t = tracked[set][way];
    if (t.state == 0 || t.line != line) continue;
    const uint32_t age = static_cast<uint32_t>(operate_stamp - t.stamp);
    if ((t.state == 1 && age > 1024) || (t.state == 3 && age > 512)) {
      t.state = 0;
      continue;
    }
    return &t;
  }
  return nullptr;
}

TrackedEntry* allocate_tracked(uint64_t line) {
  const unsigned set = tracked_set(line);
  unsigned victim = 0;
  uint32_t oldest = 0;
  for (unsigned way = 0; way < kTrackedWays; ++way) {
    TrackedEntry& t = tracked[set][way];
    if (t.state == 0) return &t;
    const uint32_t age = static_cast<uint32_t>(operate_stamp - t.stamp);
    if (way == 0 || age > oldest) {
      oldest = age;
      victim = way;
    }
  }
  return &tracked[set][victim];
}

bool recently_demanded(uint64_t line) {
  RecentEntry& r = recent[recent_index(line)];
  if (!r.valid || r.line != line) return false;
  if (static_cast<uint32_t>(operate_stamp - r.stamp) > 48) {
    r.valid = 0;
    return false;
  }
  return true;
}

void remember_demand(uint64_t line) {
  RecentEntry& r = recent[recent_index(line)];
  r.line = line;
  r.stamp = operate_stamp;
  r.valid = 1;
}

bool make_target(uint64_t line, int64_t stride, int distance,
                 bool boundary_seen, uint64_t& target) {
  const __int128 candidate = static_cast<__int128>(line) +
                             static_cast<__int128>(stride) * distance;
  const __int128 maximum = static_cast<__int128>(~uint64_t(0) >> 6);
  if (candidate < 0 || candidate > maximum) return false;
  target = static_cast<uint64_t>(candidate);
  return boundary_seen || (target >> 6) == (line >> 6);
}

bool issue_prefetch(uint64_t line, bool fill_l1, unsigned owner,
                    uint16_t generation) {
  if (recently_demanded(line) || find_tracked(line) != nullptr) return true;
  if (prefetch_line(line << 6, fill_l1 ? 1 : 0) == 0) return false;

  TrackedEntry* t = allocate_tracked(line);
  t->line = line;
  t->stamp = operate_stamp;
  t->owner = static_cast<uint16_t>(owner);
  t->generation = generation;
  t->state = 1;
  return true;
}

void note_demand(uint64_t line, bool useful, unsigned current_owner) {
  remember_demand(line);
  TrackedEntry* t = find_tracked(line);
  if (t != nullptr) {
    if (useful) adjust_utility(t->owner, t->generation, 2);
    t->state = 3;
    t->stamp = operate_stamp;
  } else if (useful) {
    PcEntry& e = pc_table[current_owner];
    if (e.valid) adjust_utility(current_owner, e.generation, 1);
  }
}

void process_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0) return;
  TrackedEntry* t = find_tracked(evicted_addr >> 6);
  if (t == nullptr) return;
  if (t->state == 2) adjust_utility(t->owner, t->generation, -2);
  t->state = 0;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(tracked, 0, sizeof(tracked));
  memset(recent, 0, sizeof(recent));
  operate_stamp = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_stamp;

  const uint64_t line = addr >> 6;
  const unsigned index = pc_index(ip);
  note_demand(line, useful_prefetch != 0, index);

  PcEntry& e = pc_table[index];
  if (!e.valid || e.ip != ip) {
    const uint16_t generation = static_cast<uint16_t>(e.generation + 1);
    e.ip = ip;
    e.last_line = line;
    e.stride = 0;
    e.generation = generation;
    e.confidence = 0;
    e.utility = 8;
    e.boundary_seen = 0;
    e.valid = 1;
    return;
  }

  const __int128 wide_delta = static_cast<__int128>(line) -
                              static_cast<__int128>(e.last_line);
  if (wide_delta != 0 && wide_delta >= -kMaxStride &&
      wide_delta <= kMaxStride) {
    const int64_t delta = static_cast<int64_t>(wide_delta);
    if (delta == e.stride) {
      if (e.confidence < 7) ++e.confidence;
      if ((line >> 6) != (e.last_line >> 6) && e.boundary_seen < 3)
        ++e.boundary_seen;
    } else {
      e.stride = delta;
      e.confidence = 1;
      e.boundary_seen = 0;
    }

    if (e.confidence >= 2) {
      int l1_degree = 1;
      if (e.confidence >= 3 && e.utility >= 9) l1_degree = 2;
      if (e.confidence >= 5 && e.utility >= 12) l1_degree = 3;

      uint64_t target;
      for (int distance = 1; distance <= l1_degree; ++distance) {
        if (!make_target(line, e.stride, distance, e.boundary_seen != 0,
                         target)) break;
        if (!issue_prefetch(target, true, index, e.generation)) break;
      }

      int l2_horizon = 0;
      if (e.confidence >= 4 && e.utility >= 9) l2_horizon = 6;
      if (e.confidence >= 5 && e.utility >= 12) l2_horizon = 9;
      if (e.confidence >= 6 && e.utility >= 14) l2_horizon = 12;
      for (int distance = l1_degree + 1; distance <= l2_horizon; ++distance) {
        if (!make_target(line, e.stride, distance, e.boundary_seen != 0,
                         target)) break;
        if (!issue_prefetch(target, false, index, e.generation)) break;
      }
    }
  } else if (wide_delta != 0) {
    e.stride = 0;
    e.confidence = 0;
    e.boundary_seen = 0;
  }

  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  process_eviction(evicted_addr);

  TrackedEntry* t = find_tracked(addr >> 6);
  if (t == nullptr) return;
  if (prefetch) {
    if (t->state == 1) t->state = 2;
  } else if (t->state == 1) {
    t->state = 3;
    t->stamp = operate_stamp;
  }
}