#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned TRACK_ENTRIES = 512;
constexpr int MIN_DEGREE = 1;
constexpr int INITIAL_DEGREE = 3;
constexpr int MAX_DEGREE = 5;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  uint8_t degree;
  uint8_t valid;
};

// State: 0 empty, 1 request pending, 2 prefetched line resident, 3 demanded line.
struct TrackEntry {
  uint64_t line;
  uint64_t owner_ip;
  uint8_t state;
  uint8_t used;
};

static_assert(IP_ENTRIES * sizeof(IpEntry) +
              TRACK_ENTRIES * sizeof(TrackEntry) <= 32768,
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

unsigned track_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line) % TRACK_ENTRIES);
}

TrackEntry *find_tracked(uint64_t line) {
  TrackEntry &entry = track_table[track_index(line)];
  return entry.state != 0 && entry.line == line ? &entry : nullptr;
}

void adjust_degree(uint64_t ip, int delta) {
  IpEntry &entry = ip_table[ip % IP_ENTRIES];
  if (!entry.valid || entry.tag != ip)
    return;
  int degree = static_cast<int>(entry.degree) + delta;
  if (degree < MIN_DEGREE) degree = MIN_DEGREE;
  if (degree > MAX_DEGREE) degree = MAX_DEGREE;
  entry.degree = static_cast<uint8_t>(degree);
}

void remember_request(uint64_t line, uint64_t ip) {
  TrackEntry &entry = track_table[track_index(line)];
  entry.line = line;
  entry.owner_ip = ip;
  entry.state = 1;
  entry.used = 0;
}

void mark_demanded(uint64_t line) {
  TrackEntry &entry = track_table[track_index(line)];
  if (entry.state != 0 && entry.line == line) {
    // Keep ownership so a useful-prefetch signal can still train its source.
    if (entry.state == 1 || entry.state == 2)
      return;
  }
  entry.line = line;
  entry.owner_ip = 0;
  entry.state = 3;
  entry.used = 0;
}

bool add_stride(uint64_t line, int64_t stride, int distance,
                uint64_t &candidate) {
  const __int128 value = static_cast<__int128>(line) +
                         static_cast<__int128>(stride) * distance;
  if (value < 0 || value > static_cast<__int128>(UINT64_MAX))
    return false;
  candidate = static_cast<uint64_t>(value);
  return (candidate >> 6) == (line >> 6);
}

void issue_stride(uint64_t line, uint64_t ip, int64_t stride, int degree) {
  for (int distance = 1; distance <= degree; ++distance) {
    uint64_t candidate;
    if (!add_stride(line, stride, distance, candidate))
      break;
    if (find_tracked(candidate) != nullptr)
      continue;
    if (prefetch_line(candidate << 6, 1) == 0)
      break;
    remember_request(candidate, ip);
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

  TrackEntry *tracked = find_tracked(line);
  if (useful_prefetch && tracked != nullptr && tracked->state == 2 &&
      !tracked->used) {
    adjust_degree(tracked->owner_ip, 1);
    tracked->used = 1;
  }
  mark_demanded(line);

  IpEntry &entry = ip_table[ip % IP_ENTRIES];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.degree = INITIAL_DEGREE;
    entry.valid = 1;
    return;
  }

  const __int128 difference = static_cast<__int128>(line) -
                              static_cast<__int128>(entry.last_line);
  entry.last_line = line;
  if (difference == 0 || difference > (1LL << 20) ||
      difference < -(1LL << 20)) {
    entry.stride = 0;
    entry.confidence = 0;
    return;
  }

  const int64_t stride = static_cast<int64_t>(difference);
  if (stride == entry.stride) {
    if (entry.confidence < 3)
      ++entry.confidence;
  } else {
    entry.stride = stride;
    entry.confidence = 1;
  }

  if (entry.confidence >= 2)
    issue_stride(line, ip, stride, entry.degree);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    TrackEntry *evicted = find_tracked(evicted_addr >> 6);
    if (evicted != nullptr) {
      if (evicted->state == 2 && !evicted->used)
        adjust_degree(evicted->owner_ip, -1);
      evicted->state = 0;
    }
  }

  TrackEntry *filled = find_tracked(addr >> 6);
  if (filled == nullptr)
    return;
  if (prefetch) {
    filled->state = 2;
  } else {
    filled->state = 3;
    filled->owner_ip = 0;
    filled->used = 0;
  }
}