#include "pf_api.h"
#include <cstddef>

namespace {
constexpr std::size_t PC_ENTRIES = 128;
constexpr std::size_t TRACK_SETS = 128;
constexpr std::size_t TRACK_WAYS = 2;
constexpr unsigned MAX_ISSUES_PER_ACCESS = 3;
constexpr uint64_t TRACK_LIFETIME = 256;
constexpr uint8_t FOOTPRINT_THRESHOLD = 4;

struct PcEntry {
  uint64_t tag;
  uint64_t page;
  uint64_t active_mask;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence[64];
  uint8_t stride_confidence;
  int8_t direction;
  bool valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t last_touch;
  uint64_t owner_tag;
  uint16_t owner_index;
  uint8_t offset;
  bool valid;
  bool prefetched;
};

static_assert(sizeof(PcEntry) * PC_ENTRIES +
              sizeof(TrackEntry) * TRACK_SETS * TRACK_WAYS +
              sizeof(uint8_t) * TRACK_SETS <= 32768,
              "prefetch metadata exceeds 32 KiB");

PcEntry pc_table[PC_ENTRIES];
TrackEntry tracked[TRACK_SETS * TRACK_WAYS];
uint8_t track_hand[TRACK_SETS];
uint64_t access_count;

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

inline std::size_t track_set(uint64_t line) {
  return static_cast<std::size_t>(mix64(line)) & (TRACK_SETS - 1);
}

inline void adjust_confidence(uint16_t owner, uint64_t tag,
                              unsigned offset, int delta) {
  if (owner >= PC_ENTRIES || offset >= 64)
    return;
  PcEntry& e = pc_table[owner];
  if (!e.valid || e.tag != tag)
    return;
  int value = static_cast<int>(e.confidence[offset]) + delta;
  if (value < 0) value = 0;
  if (value > 7) value = 7;
  e.confidence[offset] = static_cast<uint8_t>(value);
}

inline TrackEntry* find_track(uint64_t line) {
  const std::size_t base = track_set(line) * TRACK_WAYS;
  for (std::size_t i = 0; i < TRACK_WAYS; ++i) {
    TrackEntry& t = tracked[base + i];
    if (!t.valid)
      continue;
    if (access_count - t.last_touch > TRACK_LIFETIME) {
      t.valid = false;
      continue;
    }
    if (t.line == line) {
      t.last_touch = access_count;
      return &t;
    }
  }
  return nullptr;
}

inline void remember_request(uint64_t line, std::size_t owner,
                             uint64_t owner_tag, unsigned offset) {
  const std::size_t set = track_set(line);
  const std::size_t base = set * TRACK_WAYS;
  std::size_t selected = base + track_hand[set];
  uint64_t oldest = UINT64_MAX;
  for (std::size_t i = 0; i < TRACK_WAYS; ++i) {
    TrackEntry& t = tracked[base + i];
    if (!t.valid || access_count - t.last_touch > TRACK_LIFETIME) {
      selected = base + i;
      oldest = 0;
      break;
    }
    if (t.last_touch < oldest) {
      oldest = t.last_touch;
      selected = base + i;
    }
  }
  track_hand[set] = static_cast<uint8_t>((selected - base + 1) % TRACK_WAYS);
  TrackEntry& t = tracked[selected];
  t.line = line;
  t.last_touch = access_count;
  t.owner_tag = owner_tag;
  t.owner_index = static_cast<uint16_t>(owner);
  t.offset = static_cast<uint8_t>(offset);
  t.valid = true;
  t.prefetched = false;
}

inline bool issue_one(uint64_t target_line, int fill_l1,
                      std::size_t owner, uint64_t owner_tag,
                      unsigned offset) {
  if (find_track(target_line) != nullptr)
    return false;
  if (prefetch_line(target_line << 6, fill_l1) == 0)
    return false;
  remember_request(target_line, owner, owner_tag, offset);
  return true;
}

inline void learn_completed_page(PcEntry& e) {
  for (unsigned offset = 0; offset < 64; ++offset) {
    uint8_t& c = e.confidence[offset];
    if (e.active_mask & (uint64_t(1) << offset)) {
      if (c < 7) ++c;
    } else if (c > 0) {
      --c;
    }
  }
}

inline bool line_in_same_page(uint64_t line, int64_t delta,
                              uint64_t& target) {
  if (delta >= 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount)
      return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-(delta + 1)) + 1;
    if (line < amount)
      return false;
    target = line - amount;
  }
  return (target >> 6) == (line >> 6);
}

inline void issue_predictions(PcEntry& e, std::size_t owner,
                              uint64_t line, unsigned current_offset) {
  unsigned issued = 0;

  // Stride targets are issued first, but only after repeated in-page evidence.
  if (e.stride_confidence >= 2 && e.stride != 0) {
    for (int distance = 1; distance <= 2 && issued < MAX_ISSUES_PER_ACCESS;
         ++distance) {
      uint64_t target;
      if (!line_in_same_page(line, e.stride * distance, target))
        break;
      if (issue_one(target, distance == 1 ? 1 : 0, owner, e.tag,
                    static_cast<unsigned>(target & 63)))
        ++issued;
    }
  }

  uint64_t attempted = 0;
  while (issued < MAX_ISSUES_PER_ACCESS) {
    int best = -1;
    unsigned best_distance = 65;
    bool best_forward = false;
    for (unsigned offset = 0; offset < 64; ++offset) {
      const uint64_t bit = uint64_t(1) << offset;
      if ((attempted & bit) || (e.active_mask & bit) ||
          e.confidence[offset] < FOOTPRINT_THRESHOLD)
        continue;
      if (e.direction > 0 && offset <= current_offset)
        continue;
      if (e.direction < 0 && offset >= current_offset)
        continue;
      const unsigned distance = offset > current_offset
          ? offset - current_offset : current_offset - offset;
      const bool forward = offset > current_offset;
      if (distance < best_distance ||
          (distance == best_distance && forward && !best_forward)) {
        best = static_cast<int>(offset);
        best_distance = distance;
        best_forward = forward;
      }
    }
    if (best < 0)
      break;

    const unsigned offset = static_cast<unsigned>(best);
    attempted |= uint64_t(1) << offset;
    const uint64_t target = (e.page << 6) | offset;
    if (issue_one(target, best_distance <= 2 ? 1 : 0,
                  owner, e.tag, offset))
      ++issued;
  }
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(tracked, 0, sizeof(tracked));
  memset(track_hand, 0, sizeof(track_hand));
  access_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++access_count;

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63);

  TrackEntry* requested = find_track(line);
  if (requested) {
    if (useful_prefetch)
      adjust_confidence(requested->owner_index, requested->owner_tag,
                        requested->offset, 2);
    requested->valid = false;
  }

  const std::size_t index = static_cast<std::size_t>(ip) % PC_ENTRIES;
  PcEntry& e = pc_table[index];
  if (!e.valid || e.tag != ip) {
    memset(&e, 0, sizeof(e));
    e.tag = ip;
    e.page = page;
    e.last_line = line;
    e.active_mask = uint64_t(1) << offset;
    e.valid = true;
    return;
  }

  // Learn stride only from adjacent observations within the same physical page;
  // page transitions are handled by the footprint learner instead.
  if ((e.last_line >> 6) == page) {
    const int64_t delta = static_cast<int64_t>(line) -
                          static_cast<int64_t>(e.last_line);
    if (delta != 0) {
      if (delta == e.stride) {
        if (e.stride_confidence < 3) ++e.stride_confidence;
      } else {
        e.stride = delta;
        e.stride_confidence = 1;
      }
      e.direction = delta > 0 ? 1 : -1;
    }
  } else {
    e.stride_confidence = 0;
    e.stride = 0;
  }
  e.last_line = line;

  if (e.page != page) {
    learn_completed_page(e);
    e.page = page;
    e.active_mask = 0;
  }
  e.active_mask |= uint64_t(1) << offset;
  issue_predictions(e, index, line, offset);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    TrackEntry* old = find_track(evicted_addr >> 6);
    if (old) {
      if (old->prefetched)
        adjust_confidence(old->owner_index, old->owner_tag, old->offset, -2);
      old->valid = false;
    }
  }

  TrackEntry* filled = find_track(addr >> 6);
  if (filled) {
    if (prefetch)
      filled->prefetched = true;
    else
      filled->valid = false;
  }
}