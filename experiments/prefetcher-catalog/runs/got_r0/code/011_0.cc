#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 1024;
constexpr unsigned TRACK_SETS = 128;
constexpr unsigned TRACK_WAYS = 2;
constexpr int MAX_DEGREE = 4;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t valid;
  uint8_t confidence;
  uint8_t resolved;
  uint8_t useful;
};

struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint8_t state; // 0 empty, 1 request pending, 2 resident in L1D
  uint8_t padding[7];
};

static_assert(sizeof(IpEntry) == 24, "unexpected IP-table entry size");
static_assert(sizeof(TrackEntry) == 24, "unexpected tracking entry size");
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
  return static_cast<unsigned>(mix64(line) % TRACK_SETS);
}

int find_tracked(uint64_t line) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  for (unsigned way = 0; way < TRACK_WAYS; ++way) {
    const unsigned slot = base + way;
    if (track_table[slot].state != 0 && track_table[slot].line == line)
      return static_cast<int>(slot);
  }
  return -1;
}

void record_outcome(const TrackEntry &tracked, bool useful) {
  const unsigned index = static_cast<unsigned>(tracked.owner_ip % IP_ENTRIES);
  IpEntry &owner = ip_table[index];
  if (!owner.valid || owner.tag != tracked.owner_ip)
    return;

  if (owner.resolved < 255)
    ++owner.resolved;
  if (useful && owner.useful < 255)
    ++owner.useful;
  if (owner.resolved >= 64) {
    owner.resolved = static_cast<uint8_t>((owner.resolved + 1) >> 1);
    owner.useful = static_cast<uint8_t>((owner.useful + 1) >> 1);
  }
}

void resolve_and_forget(unsigned slot, bool useful) {
  if (slot >= TRACK_SETS * TRACK_WAYS || track_table[slot].state == 0)
    return;
  record_outcome(track_table[slot], useful);
  track_table[slot].state = 0;
}

void remember_request(uint64_t line, uint64_t owner_ip) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  unsigned slot = base;
  if (track_table[base].state != 0 && track_table[base].line == line) {
    slot = base;
  } else if (track_table[base + 1].state != 0 &&
             track_table[base + 1].line == line) {
    slot = base + 1;
  } else if (track_table[base].state == 0) {
    slot = base;
  } else if (track_table[base + 1].state == 0) {
    slot = base + 1;
  } else {
    slot = base + static_cast<unsigned>((mix64(line) >> 17) & 1ULL);
  }

  track_table[slot].line = line;
  track_table[slot].owner_ip = owner_ip;
  track_table[slot].state = 1;
}

int degree_for(const IpEntry &entry) {
  if (entry.resolved < 16)
    return 3;
  const unsigned useful_pct =
      (static_cast<unsigned>(entry.useful) * 100U) / entry.resolved;
  if (useful_pct < 25)
    return 1;
  if (useful_pct < 45)
    return 2;
  if (useful_pct >= 85)
    return MAX_DEGREE;
  return 3;
}

void issue_stride_prefetches(const IpEntry &entry, uint64_t owner_ip,
                             uint64_t line) {
  const int degree = degree_for(entry);
  const int64_t base = static_cast<int64_t>(line);
  const uint64_t page = line >> 6;

  for (int distance = 1; distance <= degree; ++distance) {
    const int64_t candidate_signed = base +
        static_cast<int64_t>(entry.stride) * static_cast<int64_t>(distance);
    if (candidate_signed < 0)
      break;

    const uint64_t candidate = static_cast<uint64_t>(candidate_signed);
    if ((candidate >> 6) != page)
      break;
    if (find_tracked(candidate) >= 0)
      continue;

    if (prefetch_line(candidate << 6, 1) == 0)
      break;
    remember_request(candidate, owner_ip);
  }
}
} // namespace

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
  if (tracked_slot >= 0)
    resolve_and_forget(static_cast<unsigned>(tracked_slot), useful_prefetch != 0);

  const unsigned index = static_cast<unsigned>(ip % IP_ENTRIES);
  IpEntry &entry = ip_table[index];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.resolved = 0;
    entry.useful = 0;
    entry.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(entry.last_line);
  entry.last_line = line;
  if (difference == 0 || difference > (1LL << 20) ||
      difference < -(1LL << 20))
    return;

  const int32_t stride = static_cast<int32_t>(difference);
  if (stride == entry.stride) {
    if (entry.confidence < 3)
      ++entry.confidence;
    if (entry.confidence >= 2)
      issue_stride_prefetches(entry, ip, line);
  } else {
    entry.stride = stride;
    entry.confidence = 1;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int evicted_slot = find_tracked(evicted_addr >> 6);
    if (evicted_slot >= 0)
      resolve_and_forget(static_cast<unsigned>(evicted_slot), false);
  }

  const int slot = find_tracked(addr >> 6);
  if (slot < 0)
    return;

  if (prefetch) {
    track_table[slot].state = 2;
  } else {
    // A demand fill arriving before its tracked prefetch is not a useful
    // prefetch outcome; discard the request's tracking record.
    resolve_and_forget(static_cast<unsigned>(slot), false);
  }
}