#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 256;
constexpr unsigned TRACK_ENTRIES = 1024;
constexpr unsigned MAX_PREFETCHES_PER_CALL = 4;

struct PagePattern {
  uint64_t ip;
  uint64_t last_page;
  uint64_t seen;
  uint8_t counters[16]; // 32 saturating 2-bit offset counters
  uint8_t valid;
  uint8_t page_valid;
};

// state 1: accepted and awaiting fill; state 2: currently resident.
struct TrackedLine {
  uint64_t line;
  uint32_t age;
  uint8_t state;
  uint8_t valid;
  uint8_t padding[2];
};

PagePattern patterns[IP_ENTRIES];
TrackedLine tracked[TRACK_ENTRIES];
uint32_t operation_count;

static_assert(sizeof(PagePattern) == 48, "unexpected pattern entry size");
static_assert(sizeof(TrackedLine) == 16, "unexpected tracking entry size");
static_assert(sizeof(patterns) + sizeof(tracked) + sizeof(operation_count) <= 32768,
              "metadata budget exceeded");

uint8_t get_counter(const PagePattern &entry, unsigned offset) {
  const unsigned shift = (offset & 3U) * 2U;
  return static_cast<uint8_t>((entry.counters[offset >> 2] >> shift) & 3U);
}

void set_counter(PagePattern &entry, unsigned offset, uint8_t value) {
  const unsigned shift = (offset & 3U) * 2U;
  const uint8_t mask = static_cast<uint8_t>(3U << shift);
  entry.counters[offset >> 2] = static_cast<uint8_t>(
      (entry.counters[offset >> 2] & static_cast<uint8_t>(~mask)) |
      static_cast<uint8_t>((value & 3U) << shift));
}

void train_completed_page(PagePattern &entry) {
  for (unsigned offset = 0; offset < 64; ++offset) {
    uint8_t value = get_counter(entry, offset);
    if ((entry.seen >> offset) & 1ULL) {
      if (value < 3)
        ++value;
    } else if (value > 0) {
      --value;
    }
    set_counter(entry, offset, value);
  }
}

unsigned tracker_index(uint64_t line) {
  line ^= line >> 23;
  line *= 0x2127599bf4325c37ULL;
  line ^= line >> 47;
  return static_cast<unsigned>(line % TRACK_ENTRIES);
}

bool already_tracked(uint64_t line) {
  TrackedLine &entry = tracked[tracker_index(line)];
  if (!entry.valid || entry.line != line)
    return false;
  if (entry.state == 1 &&
      static_cast<uint32_t>(operation_count - entry.age) > 1024) {
    entry.valid = 0;
    return false;
  }
  return entry.state != 0;
}

bool try_prefetch(uint64_t line) {
  if (already_tracked(line))
    return false;
  if (prefetch_line(line << 6, 1) == 0)
    return false;

  TrackedLine &entry = tracked[tracker_index(line)];
  entry.line = line;
  entry.age = operation_count;
  entry.state = 1;
  entry.valid = 1;
  return true;
}

void prefetch_page_footprint(const PagePattern &entry, uint64_t page,
                             unsigned current_offset) {
  uint64_t attempted = 0;
  unsigned issued = 0;
  const uint64_t page_seen = entry.seen;

  while (issued < MAX_PREFETCHES_PER_CALL) {
    int best_offset = -1;
    uint8_t best_confidence = 1; // require at least confidence 2
    for (unsigned offset = 0; offset < 64; ++offset) {
      const uint64_t bit = 1ULL << offset;
      if (offset == current_offset || (page_seen & bit) || (attempted & bit))
        continue;
      const uint8_t confidence = get_counter(entry, offset);
      if (confidence > best_confidence) {
        best_confidence = confidence;
        best_offset = static_cast<int>(offset);
      }
    }
    if (best_offset < 0)
      break;

    const unsigned offset = static_cast<unsigned>(best_offset);
    attempted |= 1ULL << offset;
    const uint64_t line = (page << 6) | offset;
    if (try_prefetch(line))
      ++issued;
  }
}
} // namespace

void pf_init() {
  memset(patterns, 0, sizeof(patterns));
  memset(tracked, 0, sizeof(tracked));
  operation_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;
  ++operation_count;

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63ULL);

  PagePattern &entry = patterns[ip % IP_ENTRIES];
  if (!entry.valid || entry.ip != ip) {
    memset(&entry, 0, sizeof(entry));
    entry.ip = ip;
    entry.valid = 1;
    entry.page_valid = 1;
    entry.last_page = page;
  } else if (!entry.page_valid) {
    entry.last_page = page;
    entry.page_valid = 1;
  } else if (entry.last_page != page) {
    train_completed_page(entry);
    entry.last_page = page;
    entry.seen = 0;
  }

  entry.seen |= 1ULL << offset;
  prefetch_page_footprint(entry, page, offset);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;

  if (evicted_addr != 0) {
    TrackedLine &old_entry = tracked[tracker_index(evicted_addr >> 6)];
    if (old_entry.valid && old_entry.line == (evicted_addr >> 6) &&
        old_entry.state == 2)
      old_entry.valid = 0;
  }

  const uint64_t line = addr >> 6;
  TrackedLine &entry = tracked[tracker_index(line)];
  entry.line = line;
  entry.age = operation_count;
  entry.state = 2;
  entry.valid = 1;
}