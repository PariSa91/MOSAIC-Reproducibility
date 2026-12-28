#include "pf_api.h"

namespace {
constexpr std::size_t PC_ENTRIES = 256;
constexpr std::size_t TRACK_SETS = 128;
constexpr std::size_t TRACK_WAYS = 2;
constexpr unsigned MAX_ISSUES_PER_ACCESS = 4;
constexpr uint64_t TRACK_LIFETIME = 128;
constexpr uint8_t PREDICT_THRESHOLD = 2;

struct PcEntry {
  uint64_t tag;
  uint64_t page;
  uint64_t active_mask;
  uint8_t confidence[64];
  bool valid;
};

struct TrackEntry {
  uint64_t line;
  uint64_t last_touch;
  bool valid;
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

inline void remember_request(uint64_t line) {
  const std::size_t set = track_set(line);
  const std::size_t base = set * TRACK_WAYS;
  std::size_t selected = base + track_hand[set];
  for (std::size_t i = 0; i < TRACK_WAYS; ++i) {
    if (!tracked[base + i].valid) {
      selected = base + i;
      break;
    }
  }
  track_hand[set] = static_cast<uint8_t>((selected - base + 1) % TRACK_WAYS);
  TrackEntry& t = tracked[selected];
  t.line = line;
  t.last_touch = access_count;
  t.valid = true;
}

inline void learn_page(PcEntry& e) {
  for (unsigned offset = 0; offset < 64; ++offset) {
    uint8_t& c = e.confidence[offset];
    if (e.active_mask & (uint64_t(1) << offset)) {
      if (c < 3)
        ++c;
    } else if (c > 0) {
      --c;
    }
  }
}

inline void issue_footprint(PcEntry& e, uint64_t line) {
  const unsigned current_offset = static_cast<unsigned>(line & 63);
  uint64_t attempted = 0;
  unsigned issued = 0;

  while (issued < MAX_ISSUES_PER_ACCESS) {
    int best_offset = -1;
    unsigned best_distance = 65;
    bool best_forward = false;

    for (unsigned offset = 0; offset < 64; ++offset) {
      const uint64_t bit = uint64_t(1) << offset;
      if (attempted & bit)
        continue;
      if (e.confidence[offset] < PREDICT_THRESHOLD || (e.active_mask & bit))
        continue;

      const unsigned distance = offset > current_offset
          ? offset - current_offset : current_offset - offset;
      const bool forward = offset > current_offset;
      if (distance < best_distance ||
          (distance == best_distance && forward && !best_forward)) {
        best_offset = static_cast<int>(offset);
        best_distance = distance;
        best_forward = forward;
      }
    }

    if (best_offset < 0)
      break;
    const unsigned offset = static_cast<unsigned>(best_offset);
    attempted |= uint64_t(1) << offset;
    const uint64_t target = (e.page << 6) | offset;
    if (find_track(target))
      continue;

    const int fill_l1 = best_distance <= 2 ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) == 0)
      break;
    remember_request(target);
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
  (void)useful_prefetch;
  (void)type;
  ++access_count;

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63);
  TrackEntry* requested = find_track(line);
  if (requested)
    requested->valid = false;

  PcEntry& e = pc_table[static_cast<std::size_t>(ip) % PC_ENTRIES];
  if (!e.valid || e.tag != ip) {
    memset(&e, 0, sizeof(e));
    e.tag = ip;
    e.page = page;
    e.active_mask = uint64_t(1) << offset;
    e.valid = true;
    return;
  }

  if (e.page != page) {
    learn_page(e);
    e.page = page;
    e.active_mask = 0;
  }
  e.active_mask |= uint64_t(1) << offset;
  issue_footprint(e, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;

  if (evicted_addr != 0) {
    TrackEntry* old = find_track(evicted_addr >> 6);
    if (old)
      old->valid = false;
  }

  TrackEntry* filled = find_track(addr >> 6);
  if (filled)
    filled->valid = false;
}