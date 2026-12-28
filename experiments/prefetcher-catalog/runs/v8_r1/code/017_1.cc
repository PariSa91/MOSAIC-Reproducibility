#include "pf_api.h"

#define FOOTPRINT_MIN_SUPPORT 3

namespace {
constexpr int PAGE_TRACKERS = 512;
constexpr int PENDING_ENTRIES = 256;

struct PageState {
  uint64_t page;
  uint64_t seen;
  uint64_t issued;
  uint8_t last_offset;
  int8_t direction;
  int8_t last_sign;
  uint8_t sign_run;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint8_t set;
  bool valid;
  bool filled;
};

PageState pages[PAGE_TRACKERS];
Pending pending[PENDING_ENTRIES];
uint8_t directional_support[2][64];
uint8_t set_activity[64];
uint8_t set_toll[64];
uint64_t load_count;
uint32_t pending_cursor;

uint32_t page_index(uint64_t page) {
  uint64_t h = page ^ (page >> 13) ^ (page >> 29) ^ (page >> 41);
  return static_cast<uint32_t>(h % PAGE_TRACKERS);
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) return i;
  return -1;
}

int alloc_pending(uint64_t line, int set) {
  int slot = find_pending(line);
  if (slot < 0) {
    slot = static_cast<int>(pending_cursor++ % PENDING_ENTRIES);
  }
  pending[slot].line = line;
  pending[slot].set = static_cast<uint8_t>(set & 63);
  pending[slot].valid = true;
  pending[slot].filled = false;
  return slot;
}

void add_activity(int set, unsigned amount) {
  if (set < 0 || set >= 64) return;
  unsigned v = static_cast<unsigned>(set_activity[set]) + amount;
  set_activity[set] = static_cast<uint8_t>(v > 31 ? 31 : v);
}

void adjust_toll(int set, int delta) {
  if (set < 0 || set >= 64) return;
  int v = static_cast<int>(set_toll[set]) + delta;
  if (v < 0) v = 0;
  if (v > 15) v = 15;
  set_toll[set] = static_cast<uint8_t>(v);
}

void decay_state() {
  for (int s = 0; s < 64; ++s) {
    if (set_activity[s]) --set_activity[s];
    if ((load_count & 127) == 0 && set_toll[s]) --set_toll[s];
  }
  if ((load_count & 4095) == 0) {
    for (int o = 0; o < 64; ++o) {
      directional_support[0][o] >>= 1;
      directional_support[1][o] >>= 1;
    }
  }
}
}

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(pending, 0, sizeof(pending));
  memset(directional_support, 0, sizeof(directional_support));
  memset(set_activity, 0, sizeof(set_activity));
  memset(set_toll, 0, sizeof(set_toll));
  load_count = 0;
  pending_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const int offset = static_cast<int>(line & 63);
  const int set = offset;

  ++load_count;
  decay_state();
  if (!cache_hit) add_activity(set, 1);

  if (useful_prefetch) {
    const int p = find_pending(line);
    if (p >= 0) {
      adjust_toll(pending[p].set, -2);
      pending[p].valid = false;
    } else {
      adjust_toll(set, -1);
    }
  }

  PageState &state = pages[page_index(page)];
  if (!state.valid || state.page != page) {
    state.page = page;
    state.seen = 0;
    state.issued = 0;
    state.last_offset = static_cast<uint8_t>(offset);
    state.direction = 0;
    state.last_sign = 0;
    state.sign_run = 0;
    state.valid = true;
  } else {
    int sign = 0;
    if (offset > state.last_offset) sign = 1;
    else if (offset < state.last_offset) sign = -1;
    if (sign != 0) {
      if (sign == state.last_sign) {
        if (state.sign_run < 7) ++state.sign_run;
      } else {
        state.last_sign = static_cast<int8_t>(sign);
        state.sign_run = 1;
      }
      if (state.sign_run >= 2) state.direction = static_cast<int8_t>(sign);
    }
    state.last_offset = static_cast<uint8_t>(offset);
  }

  const uint64_t current_bit = uint64_t(1) << offset;
  if ((state.seen & current_bit) == 0) {
    state.seen |= current_bit;
    // Count this footprint observation only under an established page direction.
    if (state.direction != 0) {
      const int dir_index = state.direction > 0 ? 1 : 0;
      if (directional_support[dir_index][offset] < 15)
        ++directional_support[dir_index][offset];
    }
  }

  // The page-footprint model supplies candidates; set-local toll determines admission.
  if (state.direction != 0) {
    for (int issued_now = 0; issued_now < 2; ++issued_now) {
      int best_offset = -1;
      int best_value = -1000;
      int best_distance = 0;
      int best_toll = 0;

      for (int distance = 2; distance <= 12; ++distance) {
        const int target = offset + static_cast<int>(state.direction) * distance;
        if (target < 0 || target >= 64) continue;
        const uint64_t bit = uint64_t(1) << target;
        if ((state.seen & bit) || (state.issued & bit)) continue;
        const int dir_index = state.direction > 0 ? 1 : 0;
        const int support = directional_support[dir_index][target];
        if (support < FOOTPRINT_MIN_SUPPORT) continue;

        const int activity_charge = static_cast<int>(set_activity[target] / 3);
        const int toll = static_cast<int>(set_toll[target]) + activity_charge;
        const int lead_bonus = (distance <= 5) ? 3 : 1;
        const int value = support * 2 + lead_bonus - toll;
        if (value > best_value) {
          best_value = value;
          best_offset = target;
          best_distance = distance;
          best_toll = toll;
        }
      }

      if (best_offset < 0) break;
      const uint64_t target_line = (line & ~uint64_t(63)) | static_cast<uint64_t>(best_offset);
      const int dir_index = state.direction > 0 ? 1 : 0;
      const int directional_confidence = directional_support[dir_index][best_offset];
      const int fill_l1 = (best_value >= 10 && best_toll <= 6 &&
                           directional_confidence >= FOOTPRINT_MIN_SUPPORT + 2) ? 1 : 0;
      const bool admit = fill_l1 || best_value >= 2;
      if (!admit) break;

      if (prefetch_line(target_line << 6, fill_l1) == 0) break;
      state.issued |= uint64_t(1) << best_offset;
      alloc_pending(target_line, best_offset);
      (void)best_distance;
    }
  }

  state.seen |= current_bit;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  const uint64_t line = addr >> 6;
  const int actual_set = static_cast<int>(line & 63);
  const int fill_set = (set >= 0 && set < 64) ? set : actual_set;

  if (prefetch) {
    const int p = alloc_pending(line, fill_set);
    pending[p].filled = true;
  } else {
    add_activity(fill_set, 2);
  }

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int evicted_set = static_cast<int>(evicted_line & 63);
    add_activity(evicted_set, 1);
    const int p = find_pending(evicted_line);
    if (p >= 0 && pending[p].filled) {
      adjust_toll(pending[p].set, 2);
      pending[p].valid = false;
    }
  }
}