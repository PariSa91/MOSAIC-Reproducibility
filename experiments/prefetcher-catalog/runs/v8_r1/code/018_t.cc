#include "pf_api.h"

#define JOINT_SUPPORT_MIN 1

namespace {
constexpr int PAGE_TRACKERS = 128;
constexpr int EDGE_WAYS = 4;
constexpr int RECENT_PAGES = 1;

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
  uint8_t last_offset;
  uint8_t sign_run;
  int8_t last_sign;
  int8_t direction;
  bool valid;
};

// Each source offset has independent successor rows for ascending and
// descending page-local movement.
Edge edges[64][2][EDGE_WAYS];
PageState pages[PAGE_TRACKERS];
uint8_t footprint_support[64];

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
  const int dir_index = (sign > 0) ? 0 : 1;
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
  bool recent = false;
  for (int i = 0; i < e.recent_count; ++i) {
    if (e.recent_pages[i] == h) {
      recent = true;
      break;
    }
  }
  if (!recent) {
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
}

void pf_init() {
  memset(edges, 0, sizeof(edges));
  memset(pages, 0, sizeof(pages));
  memset(footprint_support, 0, sizeof(footprint_support));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const int offset = static_cast<int>(line & 63);
  const uint64_t bit = uint64_t(1) << offset;

  PageState &state = pages[page_index(page)];
  if (!state.valid || state.page != page) {
    memset(&state, 0, sizeof(state));
    state.valid = true;
    state.page = page;
    state.last_offset = static_cast<uint8_t>(offset);
  } else if (state.last_offset != offset) {
    const int sign = (offset > state.last_offset) ? 1 : -1;
    update_direction(state, sign);
    learn_edge(state.last_offset, offset, sign, page);
    state.last_offset = static_cast<uint8_t>(offset);
  }

  if ((state.seen_offsets & bit) == 0) {
    state.seen_offsets |= bit;
    if (footprint_support[offset] < 15) ++footprint_support[offset];
  }

  // Require agreement between a direction-conditioned successor edge and
  // recurring page-footprint evidence; rank jointly supported targets.
  if (state.direction != 0) {
    const int dir_index = (state.direction > 0) ? 0 : 1;
    int best_target = -1;
    int best_score = -1;
    int best_distance = 0;
    int best_edge_support = 0;

    for (int i = 0; i < EDGE_WAYS; ++i) {
      const Edge &e = edges[offset][dir_index][i];
      if (!e.valid || e.support < JOINT_SUPPORT_MIN ||
          footprint_support[e.target] < JOINT_SUPPORT_MIN)
        continue;
      const int target = e.target;
      const int distance = (state.direction > 0) ? target - offset : offset - target;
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
      const uint64_t target_line = (line & ~uint64_t(63)) |
                                   static_cast<uint64_t>(best_target);
      const bool strong = best_edge_support >= 3 &&
                          footprint_support[best_target] >= 3;
      // A current miss raises the value of fast placement; other candidates
      // are still issued to L2 to preserve lead time with less L1 pollution.
      const int fill_l1 = (!cache_hit && strong && best_distance <= 8) ? 1 : 0;
      if (prefetch_line(target_line << 6, fill_l1) != 0)
        state.issued_offsets |= uint64_t(1) << best_target;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  (void)evicted_addr;
}