#include "pf_api.h"

namespace {
constexpr int PAIR_COUNT = 128;
constexpr int OFFSETS_PER_PAIR = 8;
constexpr int EVENT_COUNT = 512;
constexpr int PENDING_COUNT = 16;
constexpr int L1_SETS = 64;
constexpr int L1_WAYS = 12;
static const uint32_t CONFIRM_WINDOW = 48;

struct OffsetRecord {
  uint8_t valid;
  uint8_t offset;
  uint8_t support;
  uint8_t timely;
  uint8_t late;
  uint8_t waste;
  uint8_t l1_trials;
};

struct PairEntry {
  uint64_t source_page;
  uint64_t destination_page;
  uint8_t valid;
  OffsetRecord offsets[OFFSETS_PER_PAIR];
};

// Event states: 0 empty, 1 outstanding, 2 filled-unused,
// 3 late-outstanding, 4 late-filled, 5 used.
struct PrefetchEvent {
  uint64_t line;
  uint32_t age;
  uint8_t pair_index;
  uint8_t offset_index;
  uint8_t state;
  uint8_t l1;
};

struct Confirmation {
  uint64_t source_page;
  uint64_t destination_page;
  uint32_t deadline;
  uint8_t offset;
  uint8_t valid;
};

PairEntry pairs[PAIR_COUNT];
PrefetchEvent events[EVENT_COUNT];
Confirmation confirmations[PENDING_COUNT];
uint64_t resident[L1_SETS * L1_WAYS];
uint32_t load_clock;
uint32_t decay_clock;
uint64_t previous_page;
uint8_t previous_offset;
bool have_previous;
uint64_t active_destination;
uint8_t active_pair;
uint8_t active_issued;
bool active_valid;

inline void sat_inc(uint8_t &v) {
  if (v != 255) ++v;
}

inline uint32_t pair_hash(uint64_t source, uint64_t destination) {
  uint64_t x = source ^ (destination + 0x9e3779b97f4a7c15ULL + (source << 6) + (source >> 2));
  x ^= x >> 29;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x) & (PAIR_COUNT - 1);
}

inline uint32_t event_hash(uint64_t line) {
  line ^= line >> 17;
  line ^= line >> 9;
  return static_cast<uint32_t>(line) & (EVENT_COUNT - 1);
}

int find_pair(uint64_t source, uint64_t destination) {
  const uint32_t index = pair_hash(source, destination);
  const PairEntry &p = pairs[index];
  if (p.valid && p.source_page == source && p.destination_page == destination)
    return static_cast<int>(index);
  return -1;
}

int get_pair(uint64_t source, uint64_t destination) {
  const uint32_t index = pair_hash(source, destination);
  PairEntry &p = pairs[index];
  if (!p.valid || p.source_page != source || p.destination_page != destination) {
    memset(&p, 0, sizeof(p));
    p.valid = 1;
    p.source_page = source;
    p.destination_page = destination;
  }
  return static_cast<int>(index);
}

int get_offset_record(PairEntry &p, uint8_t offset, bool create) {
  int empty = -1;
  int weakest = 0;
  int weakest_support = 256;
  for (int i = 0; i < OFFSETS_PER_PAIR; ++i) {
    OffsetRecord &r = p.offsets[i];
    if (r.valid && r.offset == offset) return i;
    if (!r.valid && empty < 0) empty = i;
    if (r.valid && static_cast<int>(r.support) < weakest_support) {
      weakest_support = r.support;
      weakest = i;
    }
  }
  if (!create) return -1;
  const int chosen = empty >= 0 ? empty : weakest;
  OffsetRecord &r = p.offsets[chosen];
  memset(&r, 0, sizeof(r));
  r.valid = 1;
  r.offset = offset;
  return chosen;
}

int find_event(uint64_t line) {
  const uint32_t index = event_hash(line);
  PrefetchEvent &e = events[index];
  if (e.state == 0 || e.line != line) return -1;
  if (static_cast<uint32_t>(load_clock - e.age) > 512) {
    e.state = 0;
    return -1;
  }
  return static_cast<int>(index);
}

bool is_resident(uint64_t line) {
  const int set = static_cast<int>(line & (L1_SETS - 1));
  const uint64_t encoded = line + 1;
  const int base = set * L1_WAYS;
  for (int way = 0; way < L1_WAYS; ++way)
    if (resident[base + way] == encoded) return true;
  return false;
}

void add_confirmation(uint64_t source, uint64_t destination, uint8_t offset) {
  int chosen = -1;
  uint32_t oldest = 0;
  for (int i = 0; i < PENDING_COUNT; ++i) {
    if (!confirmations[i].valid) {
      chosen = i;
      break;
    }
    if (chosen < 0 || static_cast<int32_t>(confirmations[i].deadline - oldest) < 0) {
      chosen = i;
      oldest = confirmations[i].deadline;
    }
  }
  Confirmation &c = confirmations[chosen];
  c.source_page = source;
  c.destination_page = destination;
  c.offset = offset;
  c.deadline = load_clock + CONFIRM_WINDOW;
  c.valid = 1;
}

void confirm_observed_transitions(uint64_t page, uint8_t offset) {
  for (int i = 0; i < PENDING_COUNT; ++i) {
    Confirmation &c = confirmations[i];
    if (!c.valid) continue;
    if (static_cast<int32_t>(load_clock - c.deadline) > 0) {
      c.valid = 0;
      continue;
    }
    if (c.destination_page == page && c.offset == offset) {
      const int pi = find_pair(c.source_page, c.destination_page);
      if (pi >= 0) {
        PairEntry &p = pairs[pi];
        const int oi = get_offset_record(p, c.offset, true);
        sat_inc(p.offsets[oi].support);
      }
      c.valid = 0;
    }
  }
}

void decay_evidence() {
  for (int p = 0; p < PAIR_COUNT; ++p) {
    if (!pairs[p].valid) continue;
    for (int i = 0; i < OFFSETS_PER_PAIR; ++i) {
      OffsetRecord &r = pairs[p].offsets[i];
      if (!r.valid) continue;
      r.support >>= 1;
      r.timely >>= 1;
      r.late >>= 1;
      r.waste >>= 1;
      r.l1_trials >>= 1;
      if (r.support == 0 && r.timely == 0 && r.late == 0 && r.waste == 0 && r.l1_trials == 0)
        r.valid = 0;
    }
  }
}

void account_demand(uint64_t line, int cache_hit, int useful_prefetch) {
  const int ei = find_event(line);
  if (ei < 0) return;
  PrefetchEvent &e = events[ei];
  if (useful_prefetch) {
    if (e.pair_index < PAIR_COUNT && e.offset_index < OFFSETS_PER_PAIR) {
      OffsetRecord &r = pairs[e.pair_index].offsets[e.offset_index];
      if (e.l1 && r.valid && (e.state == 2 || e.state == 1)) sat_inc(r.timely);
    }
    e.state = 5;
    return;
  }
  if (!cache_hit && e.state == 1) {
    if (e.l1 && e.pair_index < PAIR_COUNT && e.offset_index < OFFSETS_PER_PAIR) {
      OffsetRecord &r = pairs[e.pair_index].offsets[e.offset_index];
      if (r.valid) sat_inc(r.late);
      e.state = 3;
    } else {
      // An L2-only request has no L1 fill/use callback; retire it at demand.
      e.state = 0;
    }
  }
}

void issue_for_active_page(uint64_t current_offset) {
  if (!active_valid || active_pair >= PAIR_COUNT) return;
  PairEntry &p = pairs[active_pair];
  if (!p.valid || p.destination_page != active_destination) return;

  int best = -1;
  int best_score = -100000;
  for (int i = 0; i < OFFSETS_PER_PAIR; ++i) {
    if (active_issued & (1u << i)) continue;
    OffsetRecord &r = p.offsets[i];
    if (!r.valid || r.support < 2) continue;
    if (r.offset == current_offset) {
      active_issued = static_cast<uint8_t>(active_issued | (1u << i));
      continue;
    }
    const int cost = static_cast<int>(r.late) + static_cast<int>(r.waste);
    if (cost > 2 * static_cast<int>(r.timely) + 4) continue;
    const int score = 2 * static_cast<int>(r.support) +
                      4 * static_cast<int>(r.timely) -
                      3 * static_cast<int>(r.late) -
                      4 * static_cast<int>(r.waste);
    if (score > best_score) {
      best_score = score;
      best = i;
    }
  }
  if (best < 0) return;

  OffsetRecord &r = p.offsets[best];
  const uint64_t target = (active_destination << 6) | r.offset;
  if (is_resident(target)) {
    active_issued = static_cast<uint8_t>(active_issued | (1u << best));
    return;
  }
  if (find_event(target) >= 0) {
    active_issued = static_cast<uint8_t>(active_issued | (1u << best));
    return;
  }

  // Require repeated transition evidence before the first L1 probe. Thereafter,
  // L1 placement is earned by timely reuse exceeding late and eviction costs.
  const bool fill_l1 = (r.l1_trials == 0 && r.support >= 3) ||
                       (r.timely > 0 && r.timely > r.late + r.waste);
  if (prefetch_line(target << 6, fill_l1) == 0) return;

  const uint32_t ei = event_hash(target);
  PrefetchEvent &e = events[ei];
  e.line = target;
  e.age = load_clock;
  e.pair_index = active_pair;
  e.offset_index = static_cast<uint8_t>(best);
  e.state = 1;
  e.l1 = fill_l1 ? 1 : 0;
  if (fill_l1) sat_inc(r.l1_trials);
  active_issued = static_cast<uint8_t>(active_issued | (1u << best));
}
} // namespace

void pf_init() {
  memset(pairs, 0, sizeof(pairs));
  memset(events, 0, sizeof(events));
  memset(confirmations, 0, sizeof(confirmations));
  memset(resident, 0, sizeof(resident));
  load_clock = 0;
  decay_clock = 0;
  previous_page = 0;
  previous_offset = 0;
  have_previous = false;
  active_destination = 0;
  active_pair = 0;
  active_issued = 0;
  active_valid = false;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_clock;
  if (++decay_clock >= 2048) {
    decay_clock = 0;
    decay_evidence();
  }

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63);
  account_demand(line, cache_hit, useful_prefetch);
  confirm_observed_transitions(page, offset);

  if (have_previous && page != previous_page) {
    const int pi = get_pair(previous_page, page);
    add_confirmation(previous_page, page, previous_offset);
    active_pair = static_cast<uint8_t>(pi);
    active_destination = page;
    active_issued = 0;
    active_valid = true;
    // The boundary demand itself can confirm a same-offset transition.
    confirm_observed_transitions(page, offset);
  } else if (!active_valid || active_destination != page) {
    active_valid = false;
  }

  issue_for_active_page(offset);
  previous_page = page;
  previous_offset = offset;
  have_previous = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set >= 0 && set < L1_SETS && way >= 0 && way < L1_WAYS) {
    const int slot = set * L1_WAYS + way;
    if (evicted_addr != 0) {
      const uint64_t old_line = evicted_addr >> 6;
      if (resident[slot] == old_line + 1 || resident[slot] == 0) resident[slot] = 0;
    }
    resident[slot] = line + 1;
  }

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int ei = find_event(old_line);
    if (ei >= 0) {
      PrefetchEvent &e = events[ei];
      if (e.state == 2 || e.state == 4) {
        if (e.pair_index < PAIR_COUNT && e.offset_index < OFFSETS_PER_PAIR) {
          OffsetRecord &r = pairs[e.pair_index].offsets[e.offset_index];
          if (r.valid) sat_inc(r.waste);
        }
      }
      e.state = 0;
    }
  }

  if (prefetch) {
    const int ei = find_event(line);
    if (ei >= 0) {
      PrefetchEvent &e = events[ei];
      if (e.state == 1) e.state = 2;
      else if (e.state == 3) e.state = 4;
    }
  }
}