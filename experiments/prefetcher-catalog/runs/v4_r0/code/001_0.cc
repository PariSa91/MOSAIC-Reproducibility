#include "pf_api.h"

namespace {
#define COMPANION_MIN_EVIDENCE 2
#define SET_PRESSURE_LIMIT 3

constexpr int PAGE_ENTRIES = 256;
constexpr int TRACK_ENTRIES = 1024;
constexpr int CLASS_COUNT = 64;
constexpr int SET_COUNT = 64;

struct PageHistory {
  uint64_t page_tag;
  uint64_t offsets;
  bool valid;
};

// state: 0 empty, 1 awaiting L1 fill, 2 prefetched and unused, 3 used.
struct LineTrack {
  uint64_t line_tag;
  uint8_t class_id;
  uint8_t state;
};

PageHistory page_history[PAGE_ENTRIES];
uint8_t companions[64][64];
int8_t survival[SET_COUNT][CLASS_COUNT];
uint8_t set_pressure[SET_COUNT];
LineTrack tracked[TRACK_ENTRIES];
uint64_t load_count;

inline uint32_t page_index(uint64_t page) {
  return static_cast<uint32_t>((page ^ (page >> 11) ^ (page >> 23)) % PAGE_ENTRIES);
}

inline uint32_t track_index(uint64_t line) {
  return static_cast<uint32_t>((line ^ (line >> 10) ^ (line >> 20)) % TRACK_ENTRIES);
}

inline uint8_t class_for(unsigned source_offset, unsigned target_offset) {
  const unsigned source_band = source_offset >> 3;
  const unsigned target_band = target_offset >> 3;
  return static_cast<uint8_t>(source_band * 8 + target_band);
}

inline void adjust_survival(unsigned set, unsigned cls, int delta) {
  int value = static_cast<int>(survival[set][cls]) + delta;
  if (value > 7) value = 7;
  if (value < -7) value = -7;
  survival[set][cls] = static_cast<int8_t>(value);
}

inline void increment_pair(unsigned a, unsigned b) {
  if (a == b) return;
  if (companions[a][b] < 15) ++companions[a][b];
  if (companions[b][a] < 15) ++companions[b][a];
}

void learn_page_companions(uint64_t page, unsigned offset) {
  PageHistory &entry = page_history[page_index(page)];
  if (!entry.valid || entry.page_tag != page) {
    entry.page_tag = page;
    entry.offsets = 0;
    entry.valid = true;
  }

  const uint64_t bit = uint64_t{1} << offset;
  if ((entry.offsets & bit) == 0) {
    uint64_t prior = entry.offsets;
    while (prior != 0) {
      const unsigned other = static_cast<unsigned>(__builtin_ctzll(prior));
      increment_pair(offset, other);
      prior &= prior - 1;
    }
    entry.offsets |= bit;
  }
}

void decay_survival() {
  for (int set = 0; set < SET_COUNT; ++set) {
    for (int cls = 0; cls < CLASS_COUNT; ++cls) {
      if (survival[set][cls] > 0) --survival[set][cls];
      else if (survival[set][cls] < 0) ++survival[set][cls];
    }
  }
}

bool already_tracked(uint64_t line) {
  const LineTrack &entry = tracked[track_index(line)];
  return entry.state != 0 && entry.line_tag == line;
}

void remember_request(uint64_t line, uint8_t cls) {
  LineTrack &entry = tracked[track_index(line)];
  entry.line_tag = line;
  entry.class_id = cls;
  entry.state = 1;
}

void issue_companions(uint64_t line) {
  const unsigned source_offset = static_cast<unsigned>(line & 63);
  const unsigned source_band = source_offset >> 3;
  bool chosen[64] = {};

  // Consider the best learned offsets first. A small fixed number bounds traffic.
  for (int attempt = 0; attempt < 2; ++attempt) {
    int best = -1;
    uint8_t best_evidence = 0;
    for (unsigned target = 0; target < 64; ++target) {
      if (target == source_offset || chosen[target]) continue;
      const uint8_t evidence = companions[source_offset][target];
      if (evidence > best_evidence) {
        best_evidence = evidence;
        best = static_cast<int>(target);
      }
    }
    if (best < 0 || best_evidence < COMPANION_MIN_EVIDENCE) break;
    chosen[best] = true;

    const unsigned target_offset = static_cast<unsigned>(best);
    const uint64_t target_line = (line & ~uint64_t{63}) | target_offset;
    const unsigned target_set = static_cast<unsigned>(target_line & 63);
    const uint8_t cls = class_for(source_offset, target_offset);
    if (already_tracked(target_line)) continue;

    // L1 placement is reserved for classes with positive survival evidence
    // and sets whose recent fill/unused-eviction pressure is low.
    if (survival[target_set][cls] <= 0) continue;
    if (set_pressure[target_set] > SET_PRESSURE_LIMIT) continue;

    if (prefetch_line(target_line << 6, 1) != 0)
      remember_request(target_line, cls);
    (void)source_band;
  }
}
}

void pf_init() {
  memset(page_history, 0, sizeof(page_history));
  memset(companions, 0, sizeof(companions));
  memset(survival, 1, sizeof(survival));
  memset(set_pressure, 0, sizeof(set_pressure));
  memset(tracked, 0, sizeof(tracked));
  load_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;
  const unsigned set = static_cast<unsigned>(line & 63);

  if (set_pressure[set] != 0) --set_pressure[set];

  if (useful_prefetch) {
    LineTrack &entry = tracked[track_index(line)];
    if (entry.state == 2 && entry.line_tag == line) {
      adjust_survival(set, entry.class_id, 1);
      entry.state = 3;
    }
  }

  learn_page_companions(line >> 6, static_cast<unsigned>(line & 63));
  issue_companions(line);

  ++load_count;
  if ((load_count & 0x7fff) == 0) decay_survival();
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set >= 0 && set < SET_COUNT && set_pressure[set] < 15)
    ++set_pressure[set];

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    LineTrack &old = tracked[track_index(evicted_line)];
    if (old.state != 0 && old.line_tag == evicted_line) {
      if (old.state == 2) {
        const unsigned old_set = static_cast<unsigned>(evicted_line & 63);
        adjust_survival(old_set, old.class_id, -1);
        if (set_pressure[old_set] < 13) set_pressure[old_set] += 3;
      }
      old.state = 0;
    }
  }

  const uint64_t line = addr >> 6;
  if (prefetch) {
    LineTrack &entry = tracked[track_index(line)];
    if (entry.state == 1 && entry.line_tag == line) {
      entry.state = 2;
    } else {
      // A replacement in the compact tracker lost the request metadata.
      // Keep the fill observable using a conservative same-band class.
      entry.line_tag = line;
      entry.class_id = class_for(static_cast<unsigned>(line & 63),
                                 static_cast<unsigned>(line & 63));
      entry.state = 2;
    }
  }
}