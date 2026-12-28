#include "pf_api.h"

namespace {
#define MIN_PAIR_SUPPORT 3

static const int PAGE_ENTRIES = 96;
static const int PAIR_ENTRIES = 128;
static const int REQUEST_ENTRIES = 128;
static const int CONTEXTS = 16;
static const int PAIR_CONTEXT_SLOTS = 4;
static const uint64_t REQUEST_TTL = 2048;
static const uint64_t PRESSURE_DECAY = 64;

struct PageEntry {
  uint64_t page;
  uint64_t resident;
  uint64_t age;
  bool valid;
};

struct ContextSlot {
  uint64_t offsets;
  uint8_t context;
  uint8_t valid;
  uint64_t age;
};

struct PairEntry {
  uint64_t source;
  uint64_t target;
  uint64_t age;
  bool valid;
  ContextSlot slots[PAIR_CONTEXT_SLOTS];
};

struct RequestEntry {
  uint64_t line;
  uint64_t source;
  uint64_t target;
  uint64_t age;
  uint8_t context;
  uint8_t offset;
  uint8_t filled_l1;
  bool valid;
};

PageEntry pages[PAGE_ENTRIES];
PairEntry pairs[PAIR_ENTRIES];
RequestEntry requests[REQUEST_ENTRIES];
uint16_t context_support[CONTEXTS][64];
uint8_t context_useful[CONTEXTS][64];
uint8_t set_pressure[64];
uint64_t pressure_tick[64];
uint64_t clock_tick;
uint64_t page_clock;
uint64_t pair_clock;
uint64_t request_clock;
uint64_t last_page;
uint8_t last_offset;
bool have_last_page;

int find_page(uint64_t page) {
  for (int i = 0; i < PAGE_ENTRIES; ++i)
    if (pages[i].valid && pages[i].page == page) return i;
  return -1;
}

void remove_pair_contributions(int index) {
  PairEntry &p = pairs[index];
  if (!p.valid) return;
  for (int s = 0; s < PAIR_CONTEXT_SLOTS; ++s) {
    ContextSlot &slot = p.slots[s];
    if (!slot.valid) continue;
    int c = slot.context;
    for (int off = 0; off < 64; ++off) {
      if ((slot.offsets & (uint64_t(1) << off)) && context_support[c][off])
        --context_support[c][off];
    }
  }
}

void discard_pairs_for_page(uint64_t page) {
  for (int i = 0; i < PAIR_ENTRIES; ++i) {
    if (pairs[i].valid && (pairs[i].source == page || pairs[i].target == page)) {
      remove_pair_contributions(i);
      pairs[i].valid = false;
    }
  }
}

int get_page(uint64_t page, bool create) {
  int found = find_page(page);
  if (found >= 0) {
    pages[found].age = ++page_clock;
    return found;
  }
  if (!create) return -1;

  int victim = -1;
  for (int i = 0; i < PAGE_ENTRIES; ++i) {
    if (!pages[i].valid) { victim = i; break; }
    if (victim < 0 || pages[i].age < pages[victim].age) victim = i;
  }
  if (pages[victim].valid) discard_pairs_for_page(pages[victim].page);
  pages[victim].page = page;
  pages[victim].resident = 0;
  pages[victim].age = ++page_clock;
  pages[victim].valid = true;
  return victim;
}

int find_pair(uint64_t source, uint64_t target) {
  for (int i = 0; i < PAIR_ENTRIES; ++i)
    if (pairs[i].valid && pairs[i].source == source && pairs[i].target == target)
      return i;
  return -1;
}

int get_pair(uint64_t source, uint64_t target) {
  int found = find_pair(source, target);
  if (found >= 0) {
    pairs[found].age = ++pair_clock;
    return found;
  }
  int victim = -1;
  for (int i = 0; i < PAIR_ENTRIES; ++i) {
    if (!pairs[i].valid) { victim = i; break; }
    if (victim < 0 || pairs[i].age < pairs[victim].age) victim = i;
  }
  remove_pair_contributions(victim);
  memset(&pairs[victim], 0, sizeof(PairEntry));
  pairs[victim].source = source;
  pairs[victim].target = target;
  pairs[victim].age = ++pair_clock;
  pairs[victim].valid = true;
  return victim;
}

void train_transition(uint64_t source, uint64_t target, int context, int offset) {
  int pi = get_pair(source, target);
  PairEntry &p = pairs[pi];
  p.age = ++pair_clock;

  int si = -1;
  for (int s = 0; s < PAIR_CONTEXT_SLOTS; ++s) {
    if (p.slots[s].valid && p.slots[s].context == context) { si = s; break; }
  }
  if (si < 0) {
    for (int s = 0; s < PAIR_CONTEXT_SLOTS; ++s) {
      if (!p.slots[s].valid) { si = s; break; }
    }
    if (si < 0) {
      si = 0;
      for (int s = 1; s < PAIR_CONTEXT_SLOTS; ++s)
        if (p.slots[s].age < p.slots[si].age) si = s;
      ContextSlot &old = p.slots[si];
      int old_context = old.context;
      for (int off = 0; off < 64; ++off) {
        if ((old.offsets & (uint64_t(1) << off)) && context_support[old_context][off])
          --context_support[old_context][off];
      }
    }
    p.slots[si].offsets = 0;
    p.slots[si].context = (uint8_t)context;
    p.slots[si].valid = 1;
  }

  ContextSlot &slot = p.slots[si];
  slot.age = ++pair_clock;
  uint64_t bit = uint64_t(1) << offset;
  if (!(slot.offsets & bit)) {
    slot.offsets |= bit;
    if (context_support[context][offset] < 65535)
      ++context_support[context][offset];
  }
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    if (requests[i].valid && clock_tick - requests[i].age > REQUEST_TTL)
      requests[i].valid = false;
    if (requests[i].valid && requests[i].line == line) return i;
  }
  return -1;
}

void allocate_request(uint64_t line, uint64_t source, uint64_t target,
                      int context, int offset, bool fill_l1) {
  int victim = -1;
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    if (!requests[i].valid) { victim = i; break; }
    if (victim < 0 || requests[i].age < requests[victim].age) victim = i;
  }
  RequestEntry &r = requests[victim];
  r.line = line;
  r.source = source;
  r.target = target;
  r.context = (uint8_t)context;
  r.offset = (uint8_t)offset;
  r.filled_l1 = fill_l1 ? 1 : 0;
  r.age = ++request_clock;
  r.valid = true;
}

void refresh_pressure(int set) {
  uint64_t elapsed = clock_tick - pressure_tick[set];
  uint64_t decay = elapsed / PRESSURE_DECAY;
  if (decay) {
    set_pressure[set] = decay >= set_pressure[set]
                          ? 0 : (uint8_t)(set_pressure[set] - decay);
    pressure_tick[set] += decay * PRESSURE_DECAY;
  }
}

int context_for_offset(int offset) {
  return offset >> 2;
}

void note_usefulness(const RequestEntry &r, bool useful) {
  int c = r.context;
  int off = r.offset;
  if (useful) {
    if (context_useful[c][off] < 15) ++context_useful[c][off];
  } else if (r.filled_l1 && context_useful[c][off]) {
    --context_useful[c][off];
  }
}

void issue_candidate(uint64_t source_page, int source_offset) {
  int context = context_for_offset(source_offset);
  int best_pair = -1;
  int best_offset = -1;
  int best_score = -1;
  int best_support = 0;

  for (int pi = 0; pi < PAIR_ENTRIES; ++pi) {
    PairEntry &p = pairs[pi];
    if (!p.valid || p.source != source_page) continue;
    int target_page_index = find_page(p.target);
    if (target_page_index < 0) continue;
    uint64_t resident = pages[target_page_index].resident;

    // Only transfer an offset recorded on this exact page pair and context;
    // global context support ranks candidates but cannot invent an edge target.
    uint64_t edge_offsets = 0;
    for (int si = 0; si < PAIR_CONTEXT_SLOTS; ++si) {
      const ContextSlot &slot = p.slots[si];
      if (slot.valid && slot.context == context) {
        edge_offsets = slot.offsets;
        break;
      }
    }
    if (!edge_offsets) continue;

    for (int off = 0; off < 64; ++off) {
      uint64_t bit = uint64_t(1) << off;
      if (!(edge_offsets & bit)) continue;
      int support = context_support[context][off];
      if (support < MIN_PAIR_SUPPORT) continue;
      if (resident & bit) continue;
      uint64_t target_line = (p.target << 6) | (uint64_t)off;
      if (find_request(target_line) >= 0) continue;
      int score = support * 16 + context_useful[context][off];
      if (score > best_score) {
        best_score = score;
        best_pair = pi;
        best_offset = off;
        best_support = support;
      }
    }
  }
  if (best_pair < 0) return;

  PairEntry &p = pairs[best_pair];
  uint64_t target_line = (p.target << 6) | (uint64_t)best_offset;
  int set = best_offset;
  refresh_pressure(set);
  int useful = context_useful[context][best_offset];
  bool fill_l1 = (set_pressure[set] <= 6) &&
                 (best_support >= 7 || (best_support >= 5 && useful >= 2));
  if (prefetch_line(target_line << 6, fill_l1 ? 1 : 0))
    allocate_request(target_line, source_page, p.target, context,
                     best_offset, fill_l1);
}
} // namespace

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(pairs, 0, sizeof(pairs));
  memset(requests, 0, sizeof(requests));
  memset(context_support, 0, sizeof(context_support));
  memset(context_useful, 0, sizeof(context_useful));
  memset(set_pressure, 0, sizeof(set_pressure));
  memset(pressure_tick, 0, sizeof(pressure_tick));
  clock_tick = 0;
  page_clock = 0;
  pair_clock = 0;
  request_clock = 0;
  last_page = 0;
  last_offset = 0;
  have_last_page = false;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++clock_tick;

  uint64_t line = addr >> 6;
  uint64_t page = line >> 6;
  int offset = (int)(line & 63);
  int page_index = get_page(page, true);

  if (cache_hit)
    pages[page_index].resident |= uint64_t(1) << offset;

  int req = find_request(line);
  if (req >= 0) {
    RequestEntry saved = requests[req];
    note_usefulness(saved, useful_prefetch != 0);
    requests[req].valid = false;
  }

  if (have_last_page && last_page != page) {
    int source_index = find_page(last_page);
    int target_index = find_page(page);
    if (source_index >= 0 && target_index >= 0 &&
        pages[source_index].resident != 0 && pages[target_index].resident != 0) {
      int context = context_for_offset(last_offset);
      train_transition(last_page, page, context, offset);
    }
  }

  last_page = page;
  last_offset = (uint8_t)offset;
  have_last_page = true;

  // Consult the learned partner context on every load; at most one line is issued.
  issue_candidate(page, offset);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    uint64_t old_line = evicted_addr >> 6;
    int old_page = find_page(old_line >> 6);
    if (old_page >= 0)
      pages[old_page].resident &= ~(uint64_t(1) << (old_line & 63));
    int old_req = find_request(old_line);
    if (old_req >= 0) {
      RequestEntry saved = requests[old_req];
      note_usefulness(saved, false);
      requests[old_req].valid = false;
    }
  }

  uint64_t page = line >> 6;
  int page_index = get_page(page, true);
  pages[page_index].resident |= uint64_t(1) << (line & 63);

  if (set >= 0 && set < 64) {
    refresh_pressure(set);
    if (set_pressure[set] < 15) ++set_pressure[set];
  }

  if (prefetch) {
    int req = find_request(line);
    if (req >= 0) requests[req].filled_l1 = 1;
  }
}