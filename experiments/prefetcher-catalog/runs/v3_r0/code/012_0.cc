#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 8;
constexpr int HIST_BINS = 17;  // Return counts 1..16, plus 17 or more.
constexpr int PENDING_ENTRIES = 512;
constexpr uint64_t RECORD_LIFETIME = 128;  // Same-set demand fills.
constexpr uint64_t PENDING_LIFETIME = 4096; // Global events.

struct ReturnRecord {
  uint64_t line;
  uint32_t eviction_count;
  uint64_t last_event;
  uint8_t hist[HIST_BINS];
  bool valid;
  bool outstanding;
};

struct WayState {
  uint64_t line;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint64_t event;
  bool valid;
};

ReturnRecord records[NUM_SETS][RECORDS_PER_SET];
WayState ways[NUM_SETS][NUM_WAYS];
uint32_t demand_fill_count[NUM_SETS];
Pending pending[PENDING_ENTRIES];
uint64_t event_count;

int set_for_line(uint64_t line) {
  return static_cast<int>(line % NUM_SETS);
}

int find_way(int set, uint64_t line) {
  for (int w = 0; w < NUM_WAYS; ++w)
    if (ways[set][w].valid && ways[set][w].line == line)
      return w;
  return -1;
}

int find_record(int set, uint64_t line) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (records[set][i].valid && records[set][i].line == line)
      return i;
  return -1;
}

void clear_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line)
      pending[i].valid = false;
}

bool is_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (pending[i].valid && event_count - pending[i].event > PENDING_LIFETIME)
      pending[i].valid = false;
    if (pending[i].valid && pending[i].line == line)
      return true;
  }
  return false;
}

void remember_pending(uint64_t line) {
  int slot = -1;
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (!pending[i].valid) {
      slot = i;
      break;
    }
    if (slot < 0 || pending[i].event < pending[slot].event)
      slot = i;
  }
  pending[slot].line = line;
  pending[slot].event = event_count;
  pending[slot].valid = true;
}

int allocate_record(int set) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (!records[set][i].valid)
      return i;
  int victim = 0;
  for (int i = 1; i < RECORDS_PER_SET; ++i)
    if (records[set][i].last_event < records[set][victim].last_event)
      victim = i;
  return victim;
}

void note_eviction(int set, uint64_t line) {
  int i = find_record(set, line);
  if (i < 0) {
    i = allocate_record(set);
    records[set][i] = ReturnRecord{};
    records[set][i].valid = true;
    records[set][i].line = line;
  }
  ReturnRecord &r = records[set][i];
  r.eviction_count = demand_fill_count[set];
  r.last_event = event_count;
  r.outstanding = true;
}

void train_return(int set, uint64_t line) {
  const int i = find_record(set, line);
  if (i < 0)
    return;

  ReturnRecord &r = records[set][i];
  if (!r.outstanding)
    return;

  const uint32_t elapsed = demand_fill_count[set] - r.eviction_count;
  r.outstanding = false;
  r.last_event = event_count;
  if (elapsed == 0)
    return;

  const int bin = (elapsed <= 16) ? static_cast<int>(elapsed) - 1 : 16;
  if (r.hist[bin] < 15)
    ++r.hist[bin];
}

bool issue_prefetch(uint64_t line) {
  const int set = set_for_line(line);
  if (find_way(set, line) >= 0 || is_pending(line))
    return false;
  if (prefetch_line(line << 6, 1) == 0)
    return false;
  remember_pending(line);
  return true;
}

int modal_return_count(const ReturnRecord &r, int &support, int &total) {
  int best_bin = -1;
  support = 0;
  total = 0;
  for (int b = 0; b < HIST_BINS; ++b) {
    total += r.hist[b];
    if (r.hist[b] > support) {
      support = r.hist[b];
      best_bin = b;
    }
  }
  // The final bin combines all counts >=17 and is not an exact deadline.
  if (best_bin < 0 || best_bin == 16)
    return 0;
  // Require repeated, predominantly consistent observations.
  if (support < 2 || support * 2 < total)
    return 0;
  return best_bin + 1;
}

void try_countdown_prefetch(int set, uint64_t current_line) {
  int best = -1;
  int best_remaining = 99;
  int best_support = -1;

  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    ReturnRecord &r = records[set][i];
    if (!r.valid || !r.outstanding || r.line == current_line)
      continue;

    const uint32_t elapsed = demand_fill_count[set] - r.eviction_count;
    if (elapsed > RECORD_LIFETIME) {
      r.outstanding = false;
      continue;
    }

    int support, total;
    const int target = modal_return_count(r, support, total);
    if (target == 0 || elapsed >= static_cast<uint32_t>(target))
      continue;

    const int remaining = target - static_cast<int>(elapsed);
    if (remaining > 2 || find_way(set, r.line) >= 0 || is_pending(r.line))
      continue;

    if (best < 0 || remaining < best_remaining ||
        (remaining == best_remaining && support > best_support)) {
      best = i;
      best_remaining = remaining;
      best_support = support;
    }
  }

  if (best >= 0)
    issue_prefetch(records[set][best].line);
}
}

void pf_init() {
  std::memset(records, 0, sizeof(records));
  std::memset(ways, 0, sizeof(ways));
  std::memset(demand_fill_count, 0, sizeof(demand_fill_count));
  std::memset(pending, 0, sizeof(pending));
  event_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;
  ++event_count;

  const uint64_t line = addr >> 6;
  const int set = set_for_line(line);
  clear_pending(line);
  train_return(set, line);
  try_countdown_prefetch(set, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS)
    return;
  ++event_count;

  const uint64_t line = addr >> 6;
  clear_pending(line);

  // The countdown clock advances only on demand fills, not prefetch fills.
  if (!prefetch)
    ++demand_fill_count[set];

  if (evicted_addr != 0)
    note_eviction(set, evicted_addr >> 6);

  ways[set][way].line = line;
  ways[set][way].valid = true;
}