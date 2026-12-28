#include "pf_api.h"

namespace {
constexpr unsigned STRIDE_ENTRIES = 512;
constexpr unsigned TRACK_ENTRIES = 512;
constexpr unsigned FOOTPRINT_ENTRIES = 128;
constexpr uint16_t NO_OWNER = 0xffffU;
constexpr uint32_t PENDING_TIMEOUT = 4096;

struct StrideEntry {
  uint64_t ip;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  uint8_t good;
  uint8_t bad;
  uint8_t valid;
};

// state: 1 = accepted and pending, 2 = prefetched line resident,
//        3 = demand-filled or already consumed.
struct TrackedLine {
  uint64_t line;
  uint32_t age;
  uint16_t owner;
  uint8_t state;
  uint8_t valid;
};

struct FootprintEntry {
  uint64_t ip;
  uint64_t last_page;
  uint64_t seen;
  uint8_t counters[16];
  uint8_t valid;
  uint8_t page_valid;
};

StrideEntry stride_table[STRIDE_ENTRIES];
TrackedLine tracked[TRACK_ENTRIES];
FootprintEntry footprints[FOOTPRINT_ENTRIES];
uint32_t operation_count;

static_assert(sizeof(StrideEntry) * STRIDE_ENTRIES +
              sizeof(TrackedLine) * TRACK_ENTRIES +
              sizeof(FootprintEntry) * FOOTPRINT_ENTRIES +
              sizeof(operation_count) <= 32768,
              "metadata budget exceeded");

unsigned tracker_index(uint64_t line) {
  line ^= line >> 23;
  line *= 0x2127599bf4325c37ULL;
  line ^= line >> 47;
  return static_cast<unsigned>(line % TRACK_ENTRIES);
}

uint8_t get_counter(const FootprintEntry &entry, unsigned offset) {
  const unsigned shift = (offset & 3U) * 2U;
  return static_cast<uint8_t>((entry.counters[offset >> 2] >> shift) & 3U);
}

void set_counter(FootprintEntry &entry, unsigned offset, uint8_t value) {
  const unsigned shift = (offset & 3U) * 2U;
  const uint8_t mask = static_cast<uint8_t>(3U << shift);
  entry.counters[offset >> 2] = static_cast<uint8_t>(
      (entry.counters[offset >> 2] & static_cast<uint8_t>(~mask)) |
      static_cast<uint8_t>((value & 3U) << shift));
}

void train_footprint(FootprintEntry &entry) {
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

void note_bad_prefetch(uint16_t owner) {
  if (owner < STRIDE_ENTRIES) {
    StrideEntry &entry = stride_table[owner];
    if (entry.valid && entry.bad < 15)
      ++entry.bad;
  }
}

bool line_is_tracked(uint64_t line) {
  TrackedLine &entry = tracked[tracker_index(line)];
  if (!entry.valid || entry.line != line)
    return false;
  if (entry.state == 1 &&
      static_cast<uint32_t>(operation_count - entry.age) > PENDING_TIMEOUT) {
    entry.valid = 0;
    return false;
  }
  return true;
}

bool issue_prefetch(uint64_t line, uint16_t owner) {
  if (line > (~uint64_t(0) >> 6) || line_is_tracked(line))
    return false;
  if (prefetch_line(line << 6, 1) == 0)
    return false;

  TrackedLine &entry = tracked[tracker_index(line)];
  entry.line = line;
  entry.age = operation_count;
  entry.owner = owner;
  entry.state = 1;
  entry.valid = 1;
  return true;
}

bool offset_target(uint64_t line, int64_t stride, unsigned distance,
                   uint64_t &target) {
  if (stride == 0 || stride > 256 || stride < -256)
    return false;
  const uint64_t magnitude = stride > 0
      ? static_cast<uint64_t>(stride)
      : static_cast<uint64_t>(-(stride + 1)) + 1ULL;
  const uint64_t delta = magnitude * distance;
  if (stride > 0) {
    if (line > ~uint64_t(0) - delta)
      return false;
    target = line + delta;
  } else {
    if (line < delta)
      return false;
    target = line - delta;
  }
  return target != line;
}

void prefetch_stride(uint64_t line, StrideEntry &entry, unsigned index) {
  if (entry.confidence < 2 || entry.stride == 0)
    return;

  unsigned degree = 2;
  if (entry.confidence >= 4)
    degree = 3;
  if (entry.confidence >= 6)
    degree = 4;
  if (entry.good + entry.bad >= 4) {
    if (entry.bad > entry.good + 1)
      degree = 1;
    else if (entry.good > entry.bad + 2 && entry.confidence >= 4)
      degree = 4;
  }

  for (unsigned d = 1; d <= degree; ++d) {
    uint64_t target;
    if (!offset_target(line, entry.stride, d, target))
      break;
    issue_prefetch(target, static_cast<uint16_t>(index));
  }
}

void prefetch_footprint(FootprintEntry &entry, uint64_t page,
                        unsigned current_offset) {
  const uint64_t page_seen = entry.seen;
  int best_offset = -1;
  uint8_t best_confidence = 2; // require a saturated counter of 3
  for (unsigned offset = 0; offset < 64; ++offset) {
    const uint64_t bit = 1ULL << offset;
    if (offset == current_offset || (page_seen & bit))
      continue;
    const uint8_t confidence = get_counter(entry, offset);
    if (confidence > best_confidence) {
      best_confidence = confidence;
      best_offset = static_cast<int>(offset);
    }
  }
  if (best_offset >= 0)
    issue_prefetch((page << 6) | static_cast<unsigned>(best_offset), NO_OWNER);
}
} // namespace

void pf_init() {
  memset(stride_table, 0, sizeof(stride_table));
  memset(tracked, 0, sizeof(tracked));
  memset(footprints, 0, sizeof(footprints));
  operation_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operation_count;

  const uint64_t line = addr >> 6;
  TrackedLine &demand_track = tracked[tracker_index(line)];
  if (useful_prefetch && demand_track.valid && demand_track.line == line &&
      demand_track.state == 2) {
    if (demand_track.owner < STRIDE_ENTRIES) {
      StrideEntry &owner = stride_table[demand_track.owner];
      if (owner.valid && owner.good < 15)
        ++owner.good;
    }
    demand_track.state = 3;
    demand_track.owner = NO_OWNER;
  }

  const unsigned stride_index = static_cast<unsigned>(ip % STRIDE_ENTRIES);
  StrideEntry &stride_entry = stride_table[stride_index];
  bool stable_stride = false;
  if (!stride_entry.valid || stride_entry.ip != ip) {
    memset(&stride_entry, 0, sizeof(stride_entry));
    stride_entry.ip = ip;
    stride_entry.last_line = line;
    stride_entry.valid = 1;
  } else {
    const int64_t stride = static_cast<int64_t>(line) -
                           static_cast<int64_t>(stride_entry.last_line);
    if (stride != 0 && stride >= -256 && stride <= 256) {
      if (stride == stride_entry.stride) {
        if (stride_entry.confidence < 7)
          ++stride_entry.confidence;
      } else {
        stride_entry.stride = stride;
        stride_entry.confidence = 1;
      }
      stable_stride = stride_entry.confidence >= 2;
    } else {
      stride_entry.stride = 0;
      stride_entry.confidence = 0;
    }
    stride_entry.last_line = line;
  }

  const uint64_t page = line >> 6;
  const unsigned page_offset = static_cast<unsigned>(line & 63ULL);
  FootprintEntry &footprint = footprints[ip % FOOTPRINT_ENTRIES];
  if (!footprint.valid || footprint.ip != ip) {
    memset(&footprint, 0, sizeof(footprint));
    footprint.ip = ip;
    footprint.valid = 1;
    footprint.page_valid = 1;
    footprint.last_page = page;
  } else if (!footprint.page_valid) {
    footprint.last_page = page;
    footprint.page_valid = 1;
  } else if (footprint.last_page != page) {
    train_footprint(footprint);
    footprint.last_page = page;
    footprint.seen = 0;
  }
  footprint.seen |= 1ULL << page_offset;

  if (stable_stride)
    prefetch_stride(line, stride_entry, stride_index);
  else
    prefetch_footprint(footprint, page, page_offset);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    TrackedLine &old_entry = tracked[tracker_index(old_line)];
    if (old_entry.valid && old_entry.line == old_line) {
      if (old_entry.state == 2)
        note_bad_prefetch(old_entry.owner);
      old_entry.valid = 0;
    }
  }

  const uint64_t line = addr >> 6;
  TrackedLine &entry = tracked[tracker_index(line)];
  uint16_t owner = NO_OWNER;
  if (prefetch && entry.valid && entry.line == line && entry.state == 1)
    owner = entry.owner;
  entry.line = line;
  entry.age = operation_count;
  entry.owner = owner;
  entry.state = prefetch ? 2 : 3;
  entry.valid = 1;
}