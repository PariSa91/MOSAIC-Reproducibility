#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned TRACK_SETS = 512;
constexpr unsigned TRACK_WAYS = 2;
constexpr unsigned MIN_DEGREE = 1;
constexpr unsigned MAX_DEGREE = 6;
constexpr unsigned FEEDBACK_WINDOW = 8;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  uint8_t valid;
  uint8_t degree;
  uint8_t good;
  uint8_t bad;
  uint8_t padding[6];
};

struct TrackEntry {
  uint64_t line;
  uint16_t generation;
  uint16_t owner;
  uint8_t state;  // 0 unused, 1 request pending, 2 resident in L1D
  uint8_t valid;
  uint8_t padding[2];
};

static_assert(sizeof(IpEntry) == 32, "unexpected IP entry size");
static_assert(sizeof(TrackEntry) == 16, "unexpected tracking entry size");
static_assert(IP_ENTRIES * sizeof(IpEntry) +
              TRACK_SETS * TRACK_WAYS * sizeof(TrackEntry) <= 32768,
              "metadata budget exceeded");

IpEntry ip_table[IP_ENTRIES];
TrackEntry track_table[TRACK_SETS * TRACK_WAYS];

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

unsigned track_set(uint64_t line) {
  return static_cast<unsigned>(mix64(line) & (TRACK_SETS - 1));
}

int find_tracked(uint64_t line) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  for (unsigned way = 0; way < TRACK_WAYS; ++way) {
    const unsigned slot = base + way;
    if (track_table[slot].valid && track_table[slot].line == line)
      return static_cast<int>(slot);
  }
  return -1;
}

void record_feedback(unsigned owner, uint16_t generation, bool useful) {
  if (owner >= IP_ENTRIES)
    return;
  IpEntry &entry = ip_table[owner];
  if (!entry.valid || entry.generation != generation)
    return;

  if (useful) {
    if (entry.good < FEEDBACK_WINDOW)
      ++entry.good;
  } else {
    if (entry.bad < FEEDBACK_WINDOW)
      ++entry.bad;
  }

  if (static_cast<unsigned>(entry.good) + entry.bad >= FEEDBACK_WINDOW) {
    if (entry.good >= 6 && entry.degree < MAX_DEGREE)
      ++entry.degree;
    else if (entry.bad >= 6 && entry.degree > MIN_DEGREE)
      --entry.degree;
    entry.good = 0;
    entry.bad = 0;
  }
}

void forget_tracked(uint64_t line) {
  const int slot = find_tracked(line);
  if (slot >= 0)
    track_table[static_cast<unsigned>(slot)].valid = 0;
}

void remember_request(uint64_t line, unsigned owner, uint16_t generation) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  unsigned slot = base;

  if (track_table[base].valid && track_table[base].line == line) {
    slot = base;
  } else if (track_table[base + 1].valid &&
             track_table[base + 1].line == line) {
    slot = base + 1;
  } else if (!track_table[base].valid) {
    slot = base;
  } else if (!track_table[base + 1].valid) {
    slot = base + 1;
  } else {
    slot = base + static_cast<unsigned>((mix64(line) >> 17) & 1ULL);
  }

  TrackEntry &tracked = track_table[slot];
  tracked.line = line;
  tracked.owner = static_cast<uint16_t>(owner);
  tracked.generation = generation;
  tracked.state = 1;
  tracked.valid = 1;
}

void issue_stride(uint64_t line, int32_t stride, unsigned degree,
                  unsigned owner, uint16_t generation) {
  const uint64_t page = line >> 6;
  const int64_t start = static_cast<int64_t>(line);

  for (unsigned distance = 1; distance <= degree; ++distance) {
    const int64_t candidate_signed =
        start + static_cast<int64_t>(stride) * static_cast<int64_t>(distance);
    if (candidate_signed < 0)
      break;

    const uint64_t candidate = static_cast<uint64_t>(candidate_signed);
    if ((candidate >> 6) != page)
      break;

    if (find_tracked(candidate) >= 0)
      continue;

    if (prefetch_line(candidate << 6, 1) == 0)
      break;
    remember_request(candidate, owner, generation);
  }
}
}  // namespace

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(track_table, 0, sizeof(track_table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  const int tracked_slot = find_tracked(line);
  if (useful_prefetch && tracked_slot >= 0) {
    const TrackEntry &tracked = track_table[static_cast<unsigned>(tracked_slot)];
    if (tracked.state == 2)
      record_feedback(tracked.owner, tracked.generation, true);
  }
  forget_tracked(line);

  const unsigned index = static_cast<unsigned>(ip % IP_ENTRIES);
  IpEntry &entry = ip_table[index];
  if (!entry.valid || entry.tag != ip) {
    const uint16_t next_generation =
        static_cast<uint16_t>(entry.generation + 1);
    memset(&entry, 0, sizeof(entry));
    entry.tag = ip;
    entry.last_line = line;
    entry.generation = next_generation;
    entry.valid = 1;
    entry.degree = 3;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(entry.last_line);
  entry.last_line = line;
  if (difference == 0 || difference > (1LL << 20) ||
      difference < -(1LL << 20)) {
    entry.stride = 0;
    return;
  }

  const int32_t stride = static_cast<int32_t>(difference);
  if (stride != 0 && stride == entry.stride)
    issue_stride(line, stride, entry.degree, index, entry.generation);
  entry.stride = stride;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int slot = find_tracked(evicted_line);
    if (slot >= 0) {
      const TrackEntry &tracked = track_table[static_cast<unsigned>(slot)];
      if (tracked.state == 2)
        record_feedback(tracked.owner, tracked.generation, false);
      forget_tracked(evicted_line);
    }
  }

  const uint64_t line = addr >> 6;
  const int slot = find_tracked(line);
  if (slot < 0)
    return;

  TrackEntry &tracked = track_table[static_cast<unsigned>(slot)];
  if (prefetch)
    tracked.state = 2;
  else
    tracked.valid = 0;
}