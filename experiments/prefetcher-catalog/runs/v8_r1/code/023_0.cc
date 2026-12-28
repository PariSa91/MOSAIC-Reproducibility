#include "pf_api.h"

#define JOINT_MIN_SUPPORT 1
#define REFUSAL_RETRY_LOADS 24

namespace {
constexpr int PAGE_TRACKERS = 256;
constexpr int EDGE_WAYS = 4;
constexpr int RECENT_PAGES = 4;
constexpr int PENDING_ENTRIES = 1024;

struct Edge {
  uint32_t recent_pages[RECENT_PAGES];
  uint8_t target;
  uint8_t support;
  uint8_t frequency;
  uint8_t recent_count;
  uint8_t recent_pos;
  bool valid;
};

struct PageState {
  uint64_t page;
  uint64_t seen_offsets;
  uint64_t issued_offsets;
  uint64_t retry_until;
  uint8_t retry_target;
  uint8_t last_offset;
  uint8_t sign_run;
  int8_t last_sign;
  int8_t direction;
  bool retry_valid;
  bool valid;
};

struct Pending {
  uint64_t line;
  bool valid;
};

Edge edges[64][2][EDGE_WAYS];
PageState pages[PAGE_TRACKERS];
uint8_t footprint_support[64];
uint8_t set_good[64];
uint8_t set_bad[64];
Pending pending[PENDING_ENTRIES];
uint64_t load_count;

uint32_t page_hash(uint64_t page) {
  uint64_t h = page ^ (page >> 17) ^ (page >> 31) ^ (page >> 43);
  h ^= h >> 16;
  return static_cast<uint32_t>(h);
}

uint32_t page_index(uint64_t page) {
  return page_hash(page) % PAGE_TRACKERS;
}

int find_edge(int source, int dir_index, int target) {
  for (int i = 0; i < EDGE_WAYS; ++i) {
    const Edge &e = edges[source][dir_index][i];
    if (e.valid && e.target == target) return i;
  }
  return -1;
}

void learn_edge(int source, int target, int sign, uint64_t page) {
  if (source == target || sign == 0) return;
  const int dir_index = sign > 0 ? 0 : 1;
  int slot = find_edge(source, dir_index, target);
  if (slot < 0) {
    int weakest = 0;
    int weakest_value = 0x7fffffff;
    for (int i = 0; i < EDGE_WAYS; ++i) {
      const Edge &e = edges[source][dir_index][i];
      if (!e.valid) {
        weakest = i;
        weakest_value = -1;
        break;
      }
      const int value = static_cast<int>(e.support) * 16 + e.frequency;
      if (value < weakest_value) {
        weakest_value = value;
        weakest = i;
      }
    }
    slot = weakest;
    memset(&edges[source][dir_index][slot], 0, sizeof(Edge));
    edges[source][dir_index][slot].valid = true;
    edges[source][dir_index][slot].target = static_cast<uint8_t>(target);
  }

  Edge &e = edges[source][dir_index][slot];
  if (e.frequency < 31) ++e.frequency;
  const uint32_t h = page_hash(page);
  bool recently_seen = false;
  for (int i = 0; i < e.recent_count; ++i) {
    if (e.recent_pages[i] == h) {
      recently_seen = true;
      break;
    }
  }
  if (!recently_seen) {
    if (e.support < 15) ++e.support;
    e.recent_pages[e.recent_pos] = h;
    e.recent_pos = static_cast<uint8_t>((e.recent_pos + 1) % RECENT_PAGES);
    if (e.recent_count < RECENT_PAGES) ++e.recent_count;
  }
}

void update_direction(PageState &state, int sign) {
  if (sign == 0) return;
  if (sign == state.last_sign) {
    if (state.sign_run < 7) ++state.sign_run;
  } else {
    state.last_sign = static_cast<int8_t>(sign);
    state.sign_run = 1;
  }
  if (state.sign_run >= 2) state.direction = static_cast<int8_t>(sign);
}

int pending_index(uint64_t line) {
  return static_cast<int>((line ^ (line >> 11) ^ (line >> 23)) % PENDING_ENTRIES);
}

bool pending_matches(uint64_t line) {
  const Pending &p = pending[pending_index(line)];
  return p.valid && p.line == line;
}

void record_set_outcome(int set, bool useful) {
  if (set < 0 || set >= 64) return;
  uint8_t &counter = useful ? set_good[set] : set_bad[set];
  if (counter < 31) ++counter;
}
}

void pf_init() {
  memset(edges, 0, sizeof(edges));
  memset(pages, 0, sizeof(pages));
  memset(footprint_support, 0, sizeof(footprint_support));
  memset(set_good, 0, sizeof(set_good));
  memset(set_bad, 0, sizeof(set_bad));
  memset(pending, 0, sizeof(pending));
  load_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const int offset = static_cast<int>(line & 63);
  const uint64_t bit = uint64_t(1) << offset;
  ++load_count;

  if (useful_prefetch) {
    // The useful signal identifies a successfully surviving L1 prefetch.
    record_set_outcome(offset, true);
    Pending &p = pending[pending_index(line)];
    if (p.valid && p.line == line) p.valid = false;
  }

  if ((load_count & 8191) == 0) {
    for (int i = 0; i < 64; ++i) {
      footprint_support[i] >>= 1;
      set_good[i] >>= 1;
      set_bad[i] >>= 1;
    }
  }

  PageState &state = pages[page_index(page)];
  if (!state.valid || state.page != page) {
    memset(&state, 0, sizeof(state));
    state.valid = true;
    state.page = page;
    state.last_offset = static_cast<uint8_t>(offset);
  } else if (state.last_offset != offset) {
    const int sign = offset > state.last_offset ? 1 : -1;
    update_direction(state, sign);
    learn_edge(state.last_offset, offset, sign, page);
    state.last_offset = static_cast<uint8_t>(offset);
  }

  if ((state.seen_offsets & bit) == 0) {
    state.seen_offsets |= bit;
    if (footprint_support[offset] < 15) ++footprint_support[offset];
  }

  // Transition support and independent-page footprint support jointly rank candidates.
  if (state.direction != 0) {
    const int dir_index = state.direction > 0 ? 0 : 1;
    int best_target = -1;
    int best_score = -1;
    int best_distance = 0;
    int best_edge_support = 0;

    for (int i = 0; i < EDGE_WAYS; ++i) {
      const Edge &e = edges[offset][dir_index][i];
      if (!e.valid || e.support < JOINT_MIN_SUPPORT ||
          footprint_support[e.target] < JOINT_MIN_SUPPORT)
        continue;
      const int target = e.target;
      const int distance = state.direction > 0 ? target - offset : offset - target;
      if (distance < 2 || distance > 24) continue;
      const uint64_t target_bit = uint64_t(1) << target;
      if ((state.seen_offsets & target_bit) || (state.issued_offsets & target_bit)) continue;

      const int score = static_cast<int>(e.support) *
                        static_cast<int>(footprint_support[target]) * 4 +
                        static_cast<int>(e.frequency);
      if (score > best_score || (score == best_score && distance < best_distance)) {
        best_score = score;
        best_target = target;
        best_distance = distance;
        best_edge_support = e.support;
      }
    }

    if (best_target >= 0) {
      const bool retry_waiting = state.retry_valid &&
                                 state.retry_target == best_target &&
                                 load_count < state.retry_until;
      if (!retry_waiting) {
        const uint64_t target_line = (line & ~uint64_t(63)) |
                                     static_cast<uint64_t>(best_target);
        const int evidence = static_cast<int>(set_good[best_target]) -
                             static_cast<int>(set_bad[best_target]);
        const bool well_supported = best_edge_support >= 3 &&
                                    footprint_support[best_target] >= 3;
        // Set survival feedback chooses fast L1 placement versus a less disruptive L2 request.
        const bool known_set = (set_good[best_target] + set_bad[best_target]) >= 4;
        const int fill_l1 = (!cache_hit && well_supported &&
                             (!known_set || evidence >= 1)) ? 1 : 0;
        if (prefetch_line(target_line << 6, fill_l1) != 0) {
          state.issued_offsets |= uint64_t(1) << best_target;
          state.retry_valid = false;
        } else {
          state.retry_target = static_cast<uint8_t>(best_target);
          state.retry_until = load_count + REFUSAL_RETRY_LOADS;
          state.retry_valid = true;
        }
      }
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  const uint64_t line = addr >> 6;
  const int actual_set = static_cast<int>(line & 63);
  const int fill_set = (set >= 0 && set < 64) ? set : actual_set;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    if (pending_matches(evicted_line)) {
      record_set_outcome(static_cast<int>(evicted_line & 63), false);
      pending[pending_index(evicted_line)].valid = false;
    }
  }

  if (prefetch) {
    Pending &p = pending[pending_index(line)];
    p.line = line;
    p.valid = true;
  }
  (void)fill_set;
}