#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 256;
constexpr unsigned TRACK_ENTRIES = 1023;
constexpr unsigned STRIDE_DEGREE = 3;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  uint64_t last_page;
  uint64_t seen;
  uint64_t issued;
  uint8_t counters[16]; // 64 two-bit per-page-offset confidence counters
  int32_t stride;
  uint8_t stable;
  uint8_t valid;
};

struct TrackedLine {
  uint64_t line;
  uint32_t age;
  uint8_t state; // 1: prefetch pending, 2: resident
  uint8_t valid;
  uint8_t padding[2];
};

PcEntry pc_table[IP_ENTRIES];
TrackedLine tracked[TRACK_ENTRIES];
uint32_t operation_count;

static_assert(sizeof(PcEntry) == 64, "unexpected PC-entry size");
static_assert(sizeof(TrackedLine) == 16, "unexpected tracking-entry size");
static_assert(sizeof(pc_table) + sizeof(tracked) + sizeof(operation_count) <= 32768,
              "metadata budget exceeded");

uint8_t get_counter(const PcEntry &entry, unsigned offset) {
  const unsigned shift = (offset & 3U) * 2U;
  return static_cast<uint8_t>((entry.counters[offset >> 2] >> shift) & 3U);
}

void set_counter(PcEntry &entry, unsigned offset, uint8_t value) {
  const unsigned shift = (offset & 3U) * 2U;
  const uint8_t mask = static_cast<uint8_t>(3U << shift);
  entry.counters[offset >> 2] = static_cast<uint8_t>(
      (entry.counters[offset >> 2] & static_cast<uint8_t>(~mask)) |
      static_cast<uint8_t>((value & 3U) << shift));
}

void train_page(PcEntry &entry) {
  for (unsigned offset = 0; offset < 64; ++offset) {
    uint8_t confidence = get_counter(entry, offset);
    if ((entry.seen >> offset) & 1ULL) {
      if (confidence < 3)
        ++confidence;
    } else if (confidence > 0) {
      --confidence;
    }
    set_counter(entry, offset, confidence);
  }
}

unsigned tracker_index(uint64_t line) {
  line ^= line >> 23;
  line *= 0x2127599bf4325c37ULL;
  line ^= line >> 47;
  return static_cast<unsigned>(line % TRACK_ENTRIES);
}

bool line_is_tracked(uint64_t line) {
  TrackedLine &entry = tracked[tracker_index(line)];
  if (!entry.valid || entry.line != line)
    return false;
  if (entry.state == 1 &&
      static_cast<uint32_t>(operation_count - entry.age) > 2048) {
    entry.valid = 0;
    return false;
  }
  return entry.state != 0;
}

bool try_prefetch(uint64_t line) {
  if (line_is_tracked(line))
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

void prefetch_stride(const PcEntry &entry, uint64_t line, uint64_t page,
                     unsigned &issued) {
  if (entry.stable < 2 || entry.stride == 0)
    return;

  unsigned degree = entry.stable >= 3 ? STRIDE_DEGREE : 2;
  for (unsigned distance = 1; distance <= degree && issued < 4; ++distance) {
    const int64_t candidate = static_cast<int64_t>(line) +
                              static_cast<int64_t>(entry.stride) * distance;
    if (candidate < 0 || (static_cast<uint64_t>(candidate) >> 6) != page)
      break;
    if (try_prefetch(static_cast<uint64_t>(candidate)))
      ++issued;
  }
}

void prefetch_page_offset(PcEntry &entry, uint64_t page, unsigned current_offset,
                          unsigned &issued) {
  if (issued >= 4)
    return;

  int best_offset = -1;
  uint8_t best_confidence = 2; // require a saturated, repeatedly observed offset
  unsigned best_distance = 65;
  for (unsigned offset = 0; offset < 64; ++offset) {
    const uint64_t bit = 1ULL << offset;
    if ((entry.seen & bit) || (entry.issued & bit))
      continue;
    const uint8_t confidence = get_counter(entry, offset);
    const unsigned distance = offset > current_offset
                                  ? offset - current_offset
                                  : current_offset - offset;
    if (confidence > best_confidence ||
        (confidence == best_confidence && confidence > 2 && distance < best_distance)) {
      best_confidence = confidence;
      best_distance = distance;
      best_offset = static_cast<int>(offset);
    }
  }

  if (best_offset >= 0) {
    const unsigned offset = static_cast<unsigned>(best_offset);
    if (try_prefetch((page << 6) | offset)) {
      entry.issued |= 1ULL << offset;
      ++issued;
    }
  }
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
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

  PcEntry &entry = pc_table[ip % IP_ENTRIES];
  bool page_transition = false;
  if (!entry.valid || entry.ip != ip) {
    memset(&entry, 0, sizeof(entry));
    entry.ip = ip;
    entry.last_line = line;
    entry.last_page = page;
    entry.valid = 1;
  } else if (entry.last_page != page) {
    train_page(entry);
    entry.last_page = page;
    entry.last_line = line;
    entry.seen = 0;
    entry.issued = 0;
    page_transition = true;
  } else {
    const int64_t delta = static_cast<int64_t>(line) -
                          static_cast<int64_t>(entry.last_line);
    if (delta != 0 && delta >= -16 && delta <= 16) {
      if (delta == entry.stride) {
        if (entry.stable < 3)
          ++entry.stable;
      } else {
        entry.stride = static_cast<int32_t>(delta);
        entry.stable = 1;
      }
    } else if (delta != 0) {
      entry.stable = 0;
      entry.stride = 0;
    }
    entry.last_line = line;
  }

  entry.seen |= 1ULL << offset;
  unsigned issued = 0;
  prefetch_stride(entry, line, page, issued);
  if (page_transition)
    prefetch_page_offset(entry, page, offset, issued);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackedLine &old_entry = tracked[tracker_index(evicted_line)];
    if (old_entry.valid && old_entry.line == evicted_line && old_entry.state == 2)
      old_entry.valid = 0;
  }

  const uint64_t line = addr >> 6;
  TrackedLine &entry = tracked[tracker_index(line)];
  entry.line = line;
  entry.age = operation_count;
  entry.state = 2;
  entry.valid = 1;
}