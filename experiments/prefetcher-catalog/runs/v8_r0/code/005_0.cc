#include "pf_api.h"

namespace {
static const int PAGE_TRACK_ENTRIES = 256;
static const int REQUEST_ENTRIES = 512;
static const int ROLE_MIN_SUPPORT = 2;
static const int MAX_CANDIDATES_PER_LOAD = 2;
static const int MAX_PAGE_PREFETCHES = 4;
static const int CHURN_DECAY_INTERVAL = 64;

struct RoleModel {
  uint8_t pages;
  uint8_t decay_count;
  uint8_t offset_count[64];
  uint8_t trials[64];
  uint8_t useful[64];
};

struct PageTrack {
  uint64_t page;
  uint64_t touched;
  uint64_t issued;
  uint8_t issued_count;
  uint64_t age;
  uint8_t role;
  bool valid;
};

struct RequestTrack {
  uint64_t line;
  uint64_t age;
  uint8_t set;
  uint8_t role;
  uint8_t offset;
  bool valid;
  bool filled;
};

RoleModel roles[64];
PageTrack page_tracks[PAGE_TRACK_ENTRIES];
RequestTrack requests[REQUEST_ENTRIES];
uint8_t churn[64];
uint8_t survival[64];
uint64_t churn_tick[64];
uint64_t clock_tick;
uint64_t page_age;
uint64_t request_age;

void refresh_churn(int set) {
  uint64_t elapsed = clock_tick - churn_tick[set];
  uint64_t decay = elapsed / CHURN_DECAY_INTERVAL;
  if (decay) {
    churn[set] = decay >= churn[set] ? 0 : (uint8_t)(churn[set] - decay);
    churn_tick[set] += decay * CHURN_DECAY_INTERVAL;
  }
}

void role_finalize(const PageTrack &p) {
  RoleModel &r = roles[p.role];
  if (r.decay_count >= 31) {
    r.decay_count = 0;
    if (r.pages) --r.pages;
    for (int i = 0; i < 64; ++i)
      if (r.offset_count[i]) --r.offset_count[i];
  } else {
    ++r.decay_count;
  }
  if (r.pages < 15) ++r.pages;
  for (int i = 0; i < 64; ++i) {
    if ((p.touched & (uint64_t(1) << i)) && r.offset_count[i] < 15)
      ++r.offset_count[i];
  }
}

int find_page(uint64_t page) {
  for (int i = 0; i < PAGE_TRACK_ENTRIES; ++i)
    if (page_tracks[i].valid && page_tracks[i].page == page) return i;
  return -1;
}

int allocate_page(uint64_t page, int role, int offset) {
  int victim = -1;
  for (int i = 0; i < PAGE_TRACK_ENTRIES; ++i) {
    if (!page_tracks[i].valid) { victim = i; break; }
    if (victim < 0 || page_tracks[i].age < page_tracks[victim].age) victim = i;
  }
  if (page_tracks[victim].valid) role_finalize(page_tracks[victim]);
  PageTrack &p = page_tracks[victim];
  p.page = page;
  p.role = (uint8_t)role;
  p.touched = uint64_t(1) << offset;
  p.issued = 0;
  p.issued_count = 0;
  p.age = ++page_age;
  p.valid = true;
  return victim;
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUEST_ENTRIES; ++i)
    if (requests[i].valid && requests[i].line == line) return i;
  return -1;
}

int allocate_request(uint64_t line, int set, bool filled) {
  int slot = -1;
  for (int i = 0; i < REQUEST_ENTRIES; ++i) {
    if (!requests[i].valid) { slot = i; break; }
    if (slot < 0 || requests[i].age < requests[slot].age) slot = i;
  }
  RequestTrack &r = requests[slot];
  r.line = line;
  r.set = (uint8_t)set;
  r.filled = filled;
  r.age = ++request_age;
  r.valid = true;
  return slot;
}

void train_survival(int set, bool useful) {
  if (useful) {
    if (survival[set] < 15) ++survival[set];
  } else {
    survival[set] = survival[set] > 2 ? (uint8_t)(survival[set] - 2) : 0;
  }
}

void record_role_outcome(uint8_t role, uint8_t offset, bool was_useful) {
  RoleModel &r = roles[role];
  if (r.trials[offset] >= 31) {
    r.trials[offset] >>= 1;
    r.useful[offset] >>= 1;
  }
  ++r.trials[offset];
  if (was_useful && r.useful[offset] < 31) ++r.useful[offset];
}

void consider_page_candidates(PageTrack &p, uint64_t current_line) {
  RoleModel &r = roles[p.role];
  if (r.pages < ROLE_MIN_SUPPORT) return;

  int issued_this_call = 0;
  while (issued_this_call < MAX_CANDIDATES_PER_LOAD &&
         p.issued_count < MAX_PAGE_PREFETCHES) {
    int best = -1;
    int best_count = ROLE_MIN_SUPPORT - 1;
    for (int off = 0; off < 64; ++off) {
      uint64_t bit = uint64_t(1) << off;
      if ((p.touched & bit) || (p.issued & bit)) continue;
      if (r.trials[off] >= 4 &&
          (unsigned)r.useful[off] * 4 < r.trials[off]) continue;
      if (r.offset_count[off] > best_count) {
        best = off;
        best_count = r.offset_count[off];
      }
    }
    if (best < 0) break;

    uint64_t target_line = (p.page << 6) | (uint64_t)best;
    if (target_line == current_line || find_request(target_line) >= 0) {
      p.issued |= uint64_t(1) << best;
      continue;
    }

    int set = (int)(target_line & 63);
    refresh_churn(set);
    int fill_l1 = (survival[set] >= 8 && churn[set] <= 4) ? 1 : 0;
    if (!fill_l1 && churn[set] > 10) {
      p.issued |= uint64_t(1) << best;
      continue;
    }

    if (prefetch_line(target_line << 6, fill_l1)) {
      int ri = allocate_request(target_line, set, false);
      requests[ri].role = p.role;
      requests[ri].offset = (uint8_t)best;
      p.issued |= uint64_t(1) << best;
      ++p.issued_count;
      ++issued_this_call;
    } else {
      break;
    }
  }
}
} // namespace

void pf_init() {
  memset(roles, 0, sizeof(roles));
  memset(page_tracks, 0, sizeof(page_tracks));
  memset(requests, 0, sizeof(requests));
  memset(churn, 0, sizeof(churn));
  memset(churn_tick, 0, sizeof(churn_tick));
  for (int i = 0; i < 64; ++i) survival[i] = 9;
  clock_tick = 0;
  page_age = 0;
  request_age = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  ++clock_tick;

  uint64_t line = addr >> 6;
  int set = (int)(line & 63);
  int req = find_request(line);
  if (useful_prefetch) train_survival(set, true);
  if (req >= 0) {
    record_role_outcome(requests[req].role, requests[req].offset,
                        useful_prefetch != 0);
    requests[req].valid = false;
  }

  uint64_t page = line >> 6;
  int offset = (int)(line & 63);
  int idx = find_page(page);
  if (idx < 0) {
    idx = allocate_page(page, offset, offset);
  } else {
    PageTrack &p = page_tracks[idx];
    p.age = ++page_age;
    p.touched |= uint64_t(1) << offset;
  }
  consider_page_candidates(page_tracks[idx], line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  uint64_t line = addr >> 6;
  refresh_churn(set);
  if (churn[set] < 15) ++churn[set];

  if (evicted_addr != 0) {
    int old = find_request(evicted_addr >> 6);
    if (old >= 0) {
      if (requests[old].filled) {
        train_survival(requests[old].set, false);
        record_role_outcome(requests[old].role, requests[old].offset, false);
      }
      requests[old].valid = false;
    }
  }

  if (prefetch) {
    int req = find_request(line);
    if (req >= 0) {
      requests[req].filled = true;
      requests[req].set = (uint8_t)set;
      requests[req].age = ++request_age;
    } else {
      allocate_request(line, set, true);
    }
  }
}