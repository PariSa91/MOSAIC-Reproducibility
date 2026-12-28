#include "pf_api.h"

namespace {
constexpr std::size_t PC_ENTRIES = 128;
constexpr std::size_t TRACK_SETS = 256;
constexpr std::size_t TRACK_WAYS = 2;
constexpr unsigned MAX_ISSUES_PER_ACCESS = 3;
constexpr uint64_t TRACK_LIFETIME = 256;

struct PcEntry {
  uint64_t tag;
  uint64_t page;
  uint64_t active_mask;
  uint64_t issued_mask;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence[64];
  uint8_t stride_confidence;
  uint8_t utility;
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

inline void adjust_feedback(uint16_t owner, uint64_t tag,
                            unsigned offset, bool useful) {
  if (owner >= PC_ENTRIES || offset >= 64)
    return;
  PcEntry& e = pc_table[owner];
  if (!e.valid || e.tag != tag)
    return;

  int value = static_cast<int>(e.confidence[offset]) + (useful ? 2 : -2);
  e.confidence[offset] = static_cast<uint8_t>(std::max(0, std::min(7, value)));
  int utility = static_cast<int>(e.utility) + (useful ? 1 : -1);
  e.utility = static_cast<uint8_t>(std::max(0, std::min(7, utility)));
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

inline bool issue_one(PcEntry& e, std::size_t owner, uint64_t target_line,
                      int fill_l1, unsigned offset) {
  if (offset >= 64)
    return false;
  const uint64_t bit = uint64_t(1) << offset;
  if (e.issued_mask & bit)
    return false;
  if (find_track(target_line) != nullptr)
    return false;
  if (prefetch_line(target_line << 6, fill_l1) == 0)
    return false;

  e.issued_mask |= bit;
  remember_request(target_line, owner, e.tag, offset);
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

inline bool same_page_target(uint64_t line, int64_t delta,
                             uint64_t& target) {
  const int64_t base = static_cast<int64_t>(line);
  if ((delta > 0 && base > INT64_MAX - delta) ||
      (delta < 0 && base < INT64_MIN - delta))
    return false;
  const int64_t result = base + delta;
  if (result < 0)
    return false;
  target = static_cast<uint64_t>(result);
  return (target >> 6) == (line >> 6);
}

inline void issue_predictions(PcEntry& e, std::size_t owner,
                              uint64_t line, unsigned current_offset) {
  unsigned issued = 0;

  // Repeated strides are the most specific prediction; never cross a page.
  if (e.stride_confidence >= 2 && e.stride != 0) {
    for (int distance = 1; distance <= 2 && issued < MAX_ISSUES_PER_ACCESS;
         ++distance) {
      const int64_t delta = e.stride * distance;
      uint64_t target;
      if (!same_page_target(line, delta, target))
        break;
      const unsigned offset = static_cast<unsigned>(target & 63);
      if (issue_one(e, owner, target, distance == 1 ? 1 : 0, offset))
        ++issued;
    }
  }

  // Prefer nearby, directionally plausible offsets from the learned footprint.
  uint64_t attempted = 0;
  const uint8_t threshold = e.utility >= 5 ? 4 : (e.utility >= 3 ? 5 : 6);
  while (issued < MAX_ISSUES_PER_ACCESS) {
    int best = -1;
    unsigned best_distance = 65;
    bool best_forward = false;

    for (unsigned offset = 0; offset < 64; ++offset) {
      const uint64_t bit = uint64_t(1) << offset;
      if ((attempted & bit) || (e.active_mask & bit) ||
          (e.issued_mask & bit) || e.confidence[offset] < threshold)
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
    if (issue_one(e, owner, target, best_distance <= 2 ? 1 : 0, offset))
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
    if (useful_prefetch && requested->prefetched)
      adjust_feedback(requested->owner_index, requested->owner_tag,
                      requested->offset, true);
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
    e.utility = 3;
    e.valid = true;
    return;
  }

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
  e.last_line = line;

  if (e.page != page) {
    learn_completed_page(e);
    e.page = page;
    e.active_mask = 0;
    e.issued_mask = 0;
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
        adjust_feedback(old->owner_index, old->owner_tag, old->offset, false);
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