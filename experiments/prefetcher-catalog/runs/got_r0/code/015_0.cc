#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 1024;
constexpr unsigned TRACK_SETS = 256;
constexpr unsigned TRACK_WAYS = 2;
constexpr uint8_t MIN_DEGREE = 1;
constexpr uint8_t MAX_DEGREE = 4;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t degree;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint32_t owner_signature;
  uint16_t owner_slot;
  uint8_t state; // 0 empty, 1 request pending, 2 resident in L1D
  uint8_t reserved;
};

static_assert(sizeof(IpEntry) == 24, "unexpected IP entry size");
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

void clear_tracked(uint64_t line) {
  const int slot = find_tracked(line);
  if (slot >= 0)
    track_table[static_cast<unsigned>(slot)].state = 0;
}

void remember_request(uint64_t line, unsigned owner_slot, uint64_t owner_ip) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  unsigned slot;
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
  track_table[slot].owner_slot = static_cast<uint16_t>(owner_slot);
  track_table[slot].owner_signature = static_cast<uint32_t>(owner_ip);
  track_table[slot].state = 1;
}

IpEntry *tracked_owner(const TrackEntry &tracked) {
  const unsigned slot = tracked.owner_slot;
  if (slot >= IP_ENTRIES)
    return nullptr;
  IpEntry &owner = ip_table[slot];
  if (!owner.valid || static_cast<uint32_t>(owner.tag) != tracked.owner_signature)
    return nullptr;
  return &owner;
}

void reward_useful_prefetch(uint64_t line) {
  const int slot = find_tracked(line);
  if (slot < 0)
    return;
  IpEntry *owner = tracked_owner(track_table[static_cast<unsigned>(slot)]);
  if (owner != nullptr && owner->degree < MAX_DEGREE)
    ++owner->degree;
  track_table[static_cast<unsigned>(slot)].state = 0;
}

void penalize_unused_prefetch(uint64_t line) {
  const int slot = find_tracked(line);
  if (slot < 0)
    return;
  TrackEntry &tracked = track_table[static_cast<unsigned>(slot)];
  if (tracked.state == 2) {
    IpEntry *owner = tracked_owner(tracked);
    if (owner != nullptr && owner->degree > MIN_DEGREE)
      --owner->degree;
  }
  tracked.state = 0;
}

void issue_stride(uint64_t ip, unsigned owner_slot, uint64_t line,
                  int32_t stride, uint8_t degree) {
  const uint64_t page = line >> 6;
  const int64_t origin = static_cast<int64_t>(line);

  for (int d = 1; d <= degree; ++d) {
    const int64_t candidate_signed =
        origin + static_cast<int64_t>(stride) * static_cast<int64_t>(d);
    if (candidate_signed < 0)
      break;
    const uint64_t candidate = static_cast<uint64_t>(candidate_signed);
    if ((candidate >> 6) != page)
      break;
    if (find_tracked(candidate) >= 0)
      continue;
    if (prefetch_line(candidate << 6, 1) == 0)
      break;
    remember_request(candidate, owner_slot, ip);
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
  if (useful_prefetch)
    reward_useful_prefetch(line);
  else
    clear_tracked(line);

  const unsigned slot = static_cast<unsigned>(ip % IP_ENTRIES);
  IpEntry &entry = ip_table[slot];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.degree = 2;
    entry.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(entry.last_line);
  entry.last_line = line;
  if (difference == 0 || difference > (1LL << 20) ||
      difference < -(1LL << 20)) {
    entry.stride = 0;
    entry.confidence = 0;
    return;
  }

  const int32_t stride = static_cast<int32_t>(difference);
  if (stride == entry.stride) {
    if (entry.confidence < 3)
      ++entry.confidence;
  } else {
    entry.stride = stride;
    entry.confidence = 1;
  }

  if (entry.confidence >= 2)
    issue_stride(ip, slot, line, entry.stride, entry.degree);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0)
    penalize_unused_prefetch(evicted_addr >> 6);

  const uint64_t line = addr >> 6;
  const int slot = find_tracked(line);
  if (slot < 0)
    return;

  TrackEntry &tracked = track_table[static_cast<unsigned>(slot)];
  if (prefetch)
    tracked.state = 2;
  else
    tracked.state = 0;
}