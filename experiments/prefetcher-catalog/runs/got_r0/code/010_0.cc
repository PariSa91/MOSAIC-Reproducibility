#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 1024;
constexpr unsigned TRACK_SETS = 256;
constexpr unsigned TRACK_ENTRIES = TRACK_SETS * 2;
constexpr int MAX_DEGREE = 4;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t valid;
  uint8_t confidence;
  uint8_t issued;
  uint8_t useful;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t owner_signature;
  uint8_t state; // 0 empty, 1 request pending, 2 resident
  uint8_t padding[3];
};

static_assert(sizeof(IpEntry) == 24, "unexpected IP-table entry size");
static_assert(sizeof(TrackEntry) == 16, "unexpected tracking entry size");
static_assert(IP_ENTRIES * sizeof(IpEntry) + TRACK_ENTRIES * sizeof(TrackEntry) <= 32768,
              "metadata budget exceeded");

IpEntry ip_table[IP_ENTRIES];
TrackEntry track_table[TRACK_ENTRIES];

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
  const unsigned set = track_set(line);
  for (unsigned way = 0; way < 2; ++way) {
    const unsigned slot = set + way * TRACK_SETS;
    if (track_table[slot].state != 0 && track_table[slot].line == line)
      return static_cast<int>(slot);
  }
  return -1;
}

void remember_request(uint64_t line, unsigned owner, uint64_t owner_tag) {
  const unsigned set = track_set(line);
  unsigned slot = set;
  if (track_table[set].state != 0 && track_table[set].line == line) {
    slot = set;
  } else if (track_table[set + TRACK_SETS].state != 0 &&
             track_table[set + TRACK_SETS].line == line) {
    slot = set + TRACK_SETS;
  } else if (track_table[set].state == 0) {
    slot = set;
  } else if (track_table[set + TRACK_SETS].state == 0) {
    slot = set + TRACK_SETS;
  } else {
    slot = set + static_cast<unsigned>((mix64(line) >> 17) & 1ULL) * TRACK_SETS;
  }

  TrackEntry &entry = track_table[slot];
  entry.line = line;
  entry.owner = static_cast<uint16_t>(owner);
  entry.owner_signature = static_cast<uint16_t>(owner_tag);
  entry.state = 1;
}

void forget_line(uint64_t line) {
  const int slot = find_tracked(line);
  if (slot >= 0)
    track_table[slot].state = 0;
}

int degree_for(const IpEntry &entry) {
  if (entry.issued < 8)
    return 3;
  const unsigned useful_pct =
      (static_cast<unsigned>(entry.useful) * 100U) / entry.issued;
  if (useful_pct < 25)
    return 1;
  if (useful_pct < 45)
    return 2;
  if (useful_pct >= 75)
    return MAX_DEGREE;
  return 3;
}

void note_issued(IpEntry &entry) {
  if (entry.issued < 255)
    ++entry.issued;
  if (entry.issued >= 64) {
    entry.issued = static_cast<uint8_t>((entry.issued + 1) >> 1);
    entry.useful = static_cast<uint8_t>((entry.useful + 1) >> 1);
  }
}

void note_useful(uint64_t line) {
  const int slot = find_tracked(line);
  if (slot < 0)
    return;

  const TrackEntry &tracked = track_table[slot];
  if (tracked.owner >= IP_ENTRIES)
    return;
  IpEntry &owner = ip_table[tracked.owner];
  if (owner.valid && static_cast<uint16_t>(owner.tag) == tracked.owner_signature &&
      owner.useful < owner.issued && owner.useful < 255)
    ++owner.useful;
}

void issue_stride_prefetches(IpEntry &entry, unsigned owner, uint64_t line) {
  const int degree = degree_for(entry);
  const uint64_t page = line >> 6;
  const int64_t base = static_cast<int64_t>(line);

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

    remember_request(candidate, owner, entry.tag);
    note_issued(entry);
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
    note_useful(line);

  const unsigned index = static_cast<unsigned>(ip % IP_ENTRIES);
  IpEntry &entry = ip_table[index];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.issued = 0;
    entry.useful = 0;
    entry.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(entry.last_line);
  entry.last_line = line;
  if (difference == 0 || difference > (1LL << 20) || difference < -(1LL << 20))
    return;

  const int32_t stride = static_cast<int32_t>(difference);
  if (stride == entry.stride) {
    if (entry.confidence < 3)
      ++entry.confidence;
    if (entry.confidence >= 2)
      issue_stride_prefetches(entry, index, line);
  } else {
    entry.stride = stride;
    entry.confidence = 1;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;

  if (evicted_addr != 0)
    forget_line(evicted_addr >> 6);

  const int slot = find_tracked(addr >> 6);
  if (slot >= 0)
    track_table[slot].state = 2;
}