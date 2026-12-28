#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 256;
constexpr unsigned TRACK_ENTRIES = 1021;
constexpr unsigned MAX_ISSUES_PER_ACCESS = 4;
constexpr uint16_t NO_SOURCE = 0xffff;

enum : uint8_t { KIND_NONE = 0, KIND_STRIDE = 1, KIND_FOOTPRINT = 2 };
enum : uint8_t { TRACK_PENDING = 1, TRACK_RESIDENT = 2, TRACK_USED = 3 };

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  uint64_t last_page;
  uint64_t seen;
  uint64_t issued;
  uint8_t offset_counters[16]; // 64 two-bit per-offset counters
  int32_t stride;
  uint8_t stride_confidence;
  uint8_t stride_utility;
  uint8_t footprint_utility;
  uint8_t valid;
};

struct TrackedLine {
  uint64_t line;
  uint32_t age;
  uint16_t source;
  uint8_t state;
  uint8_t kind;
};

PcEntry pc_table[IP_ENTRIES];
TrackedLine tracked[TRACK_ENTRIES];
uint32_t operation_count;

static_assert(sizeof(PcEntry) == 64, "unexpected PC-entry size");
static_assert(sizeof(TrackedLine) == 16, "unexpected tracker-entry size");
static_assert(sizeof(pc_table) + sizeof(tracked) + sizeof(operation_count) <= 32768,
              "metadata budget exceeded");

uint8_t get_offset_counter(const PcEntry &entry, unsigned offset) {
  const unsigned shift = (offset & 3U) * 2U;
  return static_cast<uint8_t>((entry.offset_counters[offset >> 2] >> shift) & 3U);
}

void set_offset_counter(PcEntry &entry, unsigned offset, uint8_t value) {
  const unsigned shift = (offset & 3U) * 2U;
  const uint8_t mask = static_cast<uint8_t>(3U << shift);
  entry.offset_counters[offset >> 2] = static_cast<uint8_t>(
      (entry.offset_counters[offset >> 2] & static_cast<uint8_t>(~mask)) |
      static_cast<uint8_t>((value & 3U) << shift));
}

unsigned tracker_index(uint64_t line) {
  line ^= line >> 23;
  line *= 0x2127599bf4325c37ULL;
  line ^= line >> 47;
  return static_cast<unsigned>(line % TRACK_ENTRIES);
}

TrackedLine *find_tracked(uint64_t line) {
  TrackedLine &entry = tracked[tracker_index(line)];
  if (!entry.state || entry.line != line)
    return nullptr;
  if (entry.state == TRACK_PENDING &&
      static_cast<uint32_t>(operation_count - entry.age) > 4096) {
    entry.state = 0;
    return nullptr;
  }
  return &entry;
}

void adjust_utility(uint16_t source, uint8_t kind, bool useful) {
  if (source >= IP_ENTRIES || kind == KIND_NONE)
    return;
  PcEntry &entry = pc_table[source];
  if (!entry.valid)
    return;
  uint8_t *counter = kind == KIND_STRIDE
                         ? &entry.stride_utility
                         : &entry.footprint_utility;
  if (useful) {
    if (*counter < 3)
      ++*counter;
  } else if (*counter > 0) {
    --*counter;
  }
}

bool add_signed_line(uint64_t line, int64_t delta, uint64_t &result) {
  if (delta >= 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount)
      return false;
    result = line + amount;
    return true;
  }
  const uint64_t amount = static_cast<uint64_t>(-(delta + 1)) + 1;
  if (line < amount)
    return false;
  result = line - amount;
  return true;
}

void train_stride(PcEntry &entry, uint64_t line) {
  int64_t delta;
  if (line >= entry.last_line) {
    const uint64_t distance = line - entry.last_line;
    if (distance > 64) {
      entry.stride = 0;
      entry.stride_confidence = 0;
      return;
    }
    delta = static_cast<int64_t>(distance);
  } else {
    const uint64_t distance = entry.last_line - line;
    if (distance > 64) {
      entry.stride = 0;
      entry.stride_confidence = 0;
      return;
    }
    delta = -static_cast<int64_t>(distance);
  }

  if (delta == 0)
    return;
  if (delta == entry.stride) {
    if (entry.stride_confidence < 3)
      ++entry.stride_confidence;
  } else {
    entry.stride = static_cast<int32_t>(delta);
    entry.stride_confidence = 1;
  }
}

void train_footprint(PcEntry &entry) {
  for (unsigned offset = 0; offset < 64; ++offset) {
    uint8_t confidence = get_offset_counter(entry, offset);
    if ((entry.seen >> offset) & 1ULL) {
      if (confidence < 3)
        ++confidence;
    } else if (confidence > 0) {
      --confidence;
    }
    set_offset_counter(entry, offset, confidence);
  }
}

bool try_prefetch(uint64_t line, uint16_t source, uint8_t kind) {
  if (find_tracked(line))
    return false;
  if (prefetch_line(line << 6, 1) == 0)
    return false;

  TrackedLine &entry = tracked[tracker_index(line)];
  entry.line = line;
  entry.age = operation_count;
  entry.source = source;
  entry.kind = kind;
  entry.state = TRACK_PENDING;
  return true;
}

unsigned prefetch_stride(const PcEntry &entry, uint16_t source, uint64_t line,
                         uint64_t page, unsigned budget) {
  if (entry.stride_confidence < 2 || entry.stride == 0 ||
      entry.stride_utility == 0)
    return 0;

  const unsigned degree = entry.stride_confidence >= 3 &&
                                  entry.stride_utility >= 2
                              ? 3
                              : 2;
  unsigned issued = 0;
  for (unsigned distance = 1; distance <= degree && issued < budget; ++distance) {
    uint64_t candidate;
    if (!add_signed_line(line,
                         static_cast<int64_t>(entry.stride) * distance,
                         candidate) ||
        (candidate >> 6) != page)
      break;
    if (try_prefetch(candidate, source, KIND_STRIDE))
      ++issued;
  }
  return issued;
}

unsigned prefetch_footprint(PcEntry &entry, uint16_t source, uint64_t page,
                            unsigned current_offset, unsigned budget) {
  if (entry.footprint_utility == 0)
    return 0;

  unsigned issued = 0;
  while (issued < budget) {
    int best_offset = -1;
    uint8_t best_confidence = 1;
    unsigned best_distance = 65;

    for (unsigned offset = 0; offset < 64; ++offset) {
      const uint64_t bit = 1ULL << offset;
      if ((entry.seen & bit) || (entry.issued & bit))
        continue;
      const uint8_t confidence = get_offset_counter(entry, offset);
      if (confidence < 2)
        continue;
      const unsigned distance = offset > current_offset
                                    ? offset - current_offset
                                    : current_offset - offset;
      if (confidence > best_confidence ||
          (confidence == best_confidence && distance < best_distance)) {
        best_confidence = confidence;
        best_distance = distance;
        best_offset = static_cast<int>(offset);
      }
    }

    if (best_offset < 0)
      break;
    const unsigned offset = static_cast<unsigned>(best_offset);
    const uint64_t candidate = (page << 6) | offset;
    if (try_prefetch(candidate, source, KIND_FOOTPRINT)) {
      entry.issued |= 1ULL << offset;
      ++issued;
    } else {
      // Do not repeatedly select a line already resident or pending.
      entry.issued |= 1ULL << offset;
    }
  }
  return issued;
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
  (void)type;
  ++operation_count;

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63ULL);

  if (useful_prefetch) {
    TrackedLine *used = find_tracked(line);
    if (used && used->state == TRACK_RESIDENT) {
      adjust_utility(used->source, used->kind, true);
      used->state = TRACK_USED;
    }
  }

  const unsigned index = static_cast<unsigned>(ip % IP_ENTRIES);
  PcEntry &entry = pc_table[index];
  if (!entry.valid || entry.ip != ip) {
    memset(&entry, 0, sizeof(entry));
    entry.ip = ip;
    entry.last_line = line;
    entry.last_page = page;
    entry.stride_utility = 2;
    entry.footprint_utility = 2;
    entry.valid = 1;
    entry.seen |= 1ULL << offset;
    return;
  }

  bool page_transition = entry.last_page != page;
  if (page_transition) {
    train_footprint(entry);
    entry.seen = 0;
    entry.issued = 0;
  }
  train_stride(entry, line);
  entry.last_line = line;
  entry.last_page = page;
  entry.seen |= 1ULL << offset;

  unsigned budget = MAX_ISSUES_PER_ACCESS;
  budget -= prefetch_stride(entry, static_cast<uint16_t>(index), line, page, budget);
  if (page_transition && budget != 0)
    prefetch_footprint(entry, static_cast<uint16_t>(index), page, offset, budget);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    TrackedLine *old = find_tracked(evicted_addr >> 6);
    if (old) {
      if (old->state == TRACK_RESIDENT)
        adjust_utility(old->source, old->kind, false);
      old->state = 0;
    }
  }

  const uint64_t line = addr >> 6;
  TrackedLine &entry = tracked[tracker_index(line)];
  const bool same_line = entry.state != 0 && entry.line == line;
  if (!same_line) {
    entry.line = line;
    entry.source = NO_SOURCE;
    entry.kind = KIND_NONE;
  }
  entry.age = operation_count;
  entry.state = TRACK_RESIDENT;

  // A fill of an already-tracked line retains its prediction source, whether
  // it arrived through a prefetch or through a demand that raced that request.
  (void)prefetch;
}