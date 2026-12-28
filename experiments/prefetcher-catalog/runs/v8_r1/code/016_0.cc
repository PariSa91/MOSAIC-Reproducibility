#include "pf_api.h"

namespace {
static const int LOADS_PER_RANK_STEP = 16;
static const int MIN_RANK_SUPPORT = 3;
static const int PAGE_TRACKERS = 512;
static const int PENDING_ENTRIES = 128;
static const int VISIT_GAP = 512;

struct PageState {
  uint64_t page;
  uint64_t seen;
  uint64_t issued;
  uint64_t last_tick;
  uint8_t progress;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint64_t issue_tick;
  bool valid;
  bool measure_latency;
};

PageState pages[PAGE_TRACKERS];
uint8_t rank_histogram[64][64];
uint16_t latency_histogram[256];
Pending pending[PENDING_ENTRIES];
uint64_t load_count;
uint32_t pending_cursor;
uint32_t latency_sample_count;

uint32_t page_index(uint64_t page) {
  uint64_t h = page ^ (page >> 13) ^ (page >> 27) ^ (page >> 41);
  return static_cast<uint32_t>(h % PAGE_TRACKERS);
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (!pending[i].valid) continue;
    if (load_count - pending[i].issue_tick > 2048) {
      pending[i].valid = false;
      continue;
    }
    if (pending[i].line == line) return i;
  }
  return -1;
}

void add_pending(uint64_t line, bool measure_latency) {
  int slot = find_pending(line);
  if (slot < 0) slot = static_cast<int>(pending_cursor++ % PENDING_ENTRIES);
  pending[slot].line = line;
  pending[slot].issue_tick = load_count;
  pending[slot].measure_latency = measure_latency;
  pending[slot].valid = true;
}

void record_latency(uint64_t delay) {
  if ((latency_sample_count & 511U) == 511U) {
    for (int i = 0; i < 256; ++i) latency_histogram[i] >>= 1;
  }
  ++latency_sample_count;
  const int bin = static_cast<int>(delay > 255 ? 255 : delay);
  if (latency_histogram[bin] != 65535) ++latency_histogram[bin];
}

int latency_quantile() {
  uint32_t total = 0;
  for (int i = 0; i < 256; ++i) total += latency_histogram[i];
  if (total == 0) return 48;
  const uint32_t goal = (total * 3 + 3) / 4;
  uint32_t cumulative = 0;
  for (int i = 0; i < 256; ++i) {
    cumulative += latency_histogram[i];
    if (cumulative >= goal) return i;
  }
  return 255;
}

int rank_horizon() {
  const int q = latency_quantile();
  int horizon = (q + LOADS_PER_RANK_STEP - 1) / LOADS_PER_RANK_STEP;
  if (horizon < 1) horizon = 1;
  if (horizon > 12) horizon = 12;
  return horizon;
}

void decay_rank_history() {
  if ((load_count & 8191ULL) != 0) return;
  for (int o = 0; o < 64; ++o)
    for (int r = 0; r < 64; ++r)
      rank_histogram[o][r] >>= 1;
}
}

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(rank_histogram, 0, sizeof(rank_histogram));
  memset(latency_histogram, 0, sizeof(latency_histogram));
  memset(pending, 0, sizeof(pending));
  load_count = 0;
  pending_cursor = 0;
  latency_sample_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  ++load_count;
  decay_rank_history();

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const int offset = static_cast<int>(line & 63);
  const uint64_t bit = uint64_t(1) << offset;

  PageState &state = pages[page_index(page)];
  if (!state.valid || state.page != page ||
      load_count - state.last_tick > static_cast<uint64_t>(VISIT_GAP)) {
    state.page = page;
    state.seen = 0;
    state.issued = 0;
    state.progress = 0;
    state.valid = true;
  }
  state.last_tick = load_count;

  if ((state.seen & bit) == 0) {
    const int rank = static_cast<int>(state.progress) + 1;
    uint8_t &count = rank_histogram[offset][rank - 1];
    if (count < 31) ++count;
    state.seen |= bit;
    if (state.progress < 64) ++state.progress;
  }

  const int horizon = rank_horizon();
  int best_offset = -1;
  int best_rank = 0;
  int best_mode_count = 0;
  int best_total = 0;
  int best_score = -2147483647;

  for (int target = 0; target < 64; ++target) {
    const uint64_t target_bit = uint64_t(1) << target;
    if ((state.seen & target_bit) || (state.issued & target_bit)) continue;

    int total = 0;
    int mode_count = 0;
    int mode_rank = 0;
    for (int r = 0; r < 64; ++r) {
      const int n = rank_histogram[target][r];
      total += n;
      if (n > mode_count) {
        mode_count = n;
        mode_rank = r + 1;
      }
    }
    if (total < MIN_RANK_SUPPORT || mode_count < 2 || mode_count * 2 < total)
      continue;

    const int distance = mode_rank - static_cast<int>(state.progress);
    if (distance <= 0 || distance > horizon) continue;
    const uint64_t target_line = (line & ~uint64_t(63)) | static_cast<uint64_t>(target);
    if (find_pending(target_line) >= 0) continue;

    const int confidence = mode_count * 100 / total;
    const int score = mode_count * 32 + (total < 31 ? total : 31) * 3
                    + confidence / 4 - distance * 8;
    if (score > best_score) {
      best_score = score;
      best_offset = target;
      best_rank = mode_rank;
      best_mode_count = mode_count;
      best_total = total;
    }
  }

  if (best_offset >= 0) {
    const int distance = best_rank - static_cast<int>(state.progress);
    const int confidence = best_mode_count * 100 / best_total;
    const bool fill_l1 = (best_total >= 5 && best_mode_count >= 4 &&
                          confidence >= 70 && distance <= 3);
    const uint64_t target_line = (line & ~uint64_t(63)) |
                                 static_cast<uint64_t>(best_offset);
    if (prefetch_line(target_line << 6, fill_l1 ? 1 : 0) != 0) {
      state.issued |= uint64_t(1) << best_offset;
      add_pending(target_line, fill_l1);
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)evicted_addr;
  if (!prefetch) return;

  const uint64_t line = addr >> 6;
  const int slot = find_pending(line);
  if (slot < 0) return;

  if (pending[slot].measure_latency) {
    const uint64_t delay = load_count - pending[slot].issue_tick;
    record_latency(delay);
  }
  pending[slot].valid = false;
}