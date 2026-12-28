#include "pf_api.h"

namespace {
#define PF_MIN_COUNT 3

constexpr int PC_ENTRIES = 1024;
constexpr int PAGE_ENTRIES = 256;
constexpr int OUTSTANDING_ENTRIES = 4096;
constexpr int SETS = 64;
constexpr int BINS = 4;

struct PcEntry {
  uint64_t tag;
  uint8_t count[64];
  bool valid;
};

struct PageEntry {
  uint64_t tag;
  uint64_t seen;
  uint64_t issued;
  bool valid;
};

struct PrefetchRecord {
  uint64_t line;
  uint64_t pressure_at_fill;
  uint8_t set;
  bool valid;
};

PcEntry pc_table[PC_ENTRIES];
PageEntry page_table[PAGE_ENTRIES];
PrefetchRecord outstanding[OUTSTANDING_ENTRIES];
uint64_t set_pressure[SETS];
uint16_t useful_hist[SETS][BINS];
uint16_t unused_hist[SETS][BINS];

int pressure_bin(uint64_t delta) {
  if (delta <= 2) return 0;
  if (delta <= 7) return 1;
  if (delta <= 15) return 2;
  return 3;
}

void age_histogram(int set) {
  unsigned total = 0;
  for (int b = 0; b < BINS; ++b)
    total += useful_hist[set][b] + unused_hist[set][b];
  if (total >= 240) {
    for (int b = 0; b < BINS; ++b) {
      useful_hist[set][b] >>= 1;
      unused_hist[set][b] >>= 1;
    }
  }
}

void record_outcome(const PrefetchRecord &r, bool useful) {
  const uint64_t delta = set_pressure[r.set] - r.pressure_at_fill;
  const int bin = pressure_bin(delta);
  age_histogram(r.set);
  if (useful) {
    if (useful_hist[r.set][bin] < 255) ++useful_hist[r.set][bin];
  } else {
    if (unused_hist[r.set][bin] < 255) ++unused_hist[r.set][bin];
  }
}

int find_record(uint64_t line) {
  const unsigned start = static_cast<unsigned>((line * 2654435761ULL) % OUTSTANDING_ENTRIES);
  for (int n = 0; n < OUTSTANDING_ENTRIES; ++n) {
    const int i = static_cast<int>((start + static_cast<unsigned>(n)) % OUTSTANDING_ENTRIES);
    if (outstanding[i].valid && outstanding[i].line == line) return i;
  }
  return -1;
}

void remember_prefetch(uint64_t line, int set) {
  const int old = find_record(line);
  if (old >= 0) return;
  const unsigned start = static_cast<unsigned>((line * 2654435761ULL) % OUTSTANDING_ENTRIES);
  int slot = -1;
  for (int n = 0; n < OUTSTANDING_ENTRIES; ++n) {
    const int i = static_cast<int>((start + static_cast<unsigned>(n)) % OUTSTANDING_ENTRIES);
    if (!outstanding[i].valid) { slot = i; break; }
  }
  if (slot < 0) slot = static_cast<int>(start);
  outstanding[slot].line = line;
  outstanding[slot].set = static_cast<uint8_t>(set);
  outstanding[slot].pressure_at_fill = set_pressure[set];
  outstanding[slot].valid = true;
}

// A set with early unused evictions and few lines surviving to later use is
// treated as a poor L1 placement site. L2 remains available as a less
// disruptive destination; suppression requires substantial negative evidence.
int choose_destination(int set) {
  unsigned useful_total = 0, unused_total = 0;
  unsigned early_unused = 0, late_useful = 0;
  for (int b = 0; b < BINS; ++b) {
    useful_total += useful_hist[set][b];
    unused_total += unused_hist[set][b];
    if (b <= 1) early_unused += unused_hist[set][b];
    if (b >= 2) late_useful += useful_hist[set][b];
  }
  const unsigned samples = useful_total + unused_total;
  if (samples >= 20 && unused_total >= 5 * (useful_total + 1)) return -1;
  if (samples >= 6 && early_unused >= 4 && early_unused > late_useful + 2) return 0;
  return 1;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(page_table, 0, sizeof(page_table));
  memset(outstanding, 0, sizeof(outstanding));
  memset(set_pressure, 0, sizeof(set_pressure));
  memset(useful_hist, 0, sizeof(useful_hist));
  memset(unused_hist, 0, sizeof(unused_hist));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & 63ULL);
  ++set_pressure[set];

  if (useful_prefetch) {
    const int r = find_record(line);
    if (r >= 0) {
      record_outcome(outstanding[r], true);
      outstanding[r].valid = false;
    }
  }

  const uint64_t page_tag = line >> 6;
  const unsigned page_index = static_cast<unsigned>(page_tag % PAGE_ENTRIES);
  PageEntry &page = page_table[page_index];
  if (!page.valid || page.tag != page_tag) {
    page.tag = page_tag;
    page.seen = 0;
    page.issued = 0;
    page.valid = true;
  }
  const unsigned offset = static_cast<unsigned>(line & 63ULL);
  page.seen |= (1ULL << offset);

  PcEntry &pc = pc_table[ip % PC_ENTRIES];
  if (!pc.valid || pc.tag != ip) {
    memset(&pc, 0, sizeof(pc));
    pc.valid = true;
    pc.tag = ip;
  }
  if (pc.count[offset] < 15) ++pc.count[offset];

  // Reuse a learned per-PC page-offset footprint. Limit each load to two
  // candidates, and issue each candidate at most once per physical page.
  for (int issued_now = 0; issued_now < 2; ++issued_now) {
    int best_offset = -1;
    int best_count = PF_MIN_COUNT - 1;
    for (int o = 0; o < 64; ++o) {
      if (o == static_cast<int>(offset)) continue;
      const uint64_t bit = 1ULL << o;
      if ((page.seen & bit) || (page.issued & bit)) continue;
      if (pc.count[o] > best_count) {
        best_count = pc.count[o];
        best_offset = o;
      }
    }
    if (best_offset < 0) break;

    const uint64_t target_line = (page_tag << 6) | static_cast<uint64_t>(best_offset);
    const int destination = choose_destination(static_cast<int>(target_line & 63ULL));
    if (destination < 0) {
      page.issued |= (1ULL << best_offset);
      continue;
    }
    const int accepted = prefetch_line(target_line << 6, destination);
    if (accepted != 0) {
      page.issued |= (1ULL << best_offset);
      if (destination == 1) remember_prefetch(target_line, static_cast<int>(target_line & 63ULL));
    } else {
      break;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  const int safe_set = set & 63;
  ++set_pressure[safe_set];

  if (evicted_addr != 0) {
    const int old = find_record(evicted_addr >> 6);
    if (old >= 0) {
      record_outcome(outstanding[old], false);
      outstanding[old].valid = false;
    }
  }

  if (prefetch) remember_prefetch(addr >> 6, safe_set);
}