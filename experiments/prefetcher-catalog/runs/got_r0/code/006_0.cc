#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned TRACK_ENTRIES = 1024;
constexpr int MAX_STRIDE = 1 << 20;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint8_t state; // 0 empty, 1 request pending, 2 resident
};

IpEntry ip_table[IP_ENTRIES];
TrackEntry track_table[TRACK_ENTRIES];
uint32_t issued_count;
uint32_t useful_count;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

unsigned ip_index(uint64_t ip) {
  return static_cast<unsigned>(mix64(ip >> 2) % IP_ENTRIES);
}

unsigned track_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line) % TRACK_ENTRIES);
}

bool is_tracked(uint64_t line) {
  const TrackEntry &entry = track_table[track_index(line)];
  return entry.state != 0 && entry.line == line;
}

void remember_request(uint64_t line) {
  TrackEntry &entry = track_table[track_index(line)];
  entry.line = line;
  entry.state = 1;
}

int choose_degree(uint8_t confidence) {
  if (issued_count < 32) return 3;
  if (useful_count * 100U >= issued_count * 68U && confidence >= 2) return 4;
  if (useful_count * 100U < issued_count * 40U) return 2;
  return 3;
}

void issue_stride(uint64_t line, int32_t stride, int degree) {
  const uint64_t page = line >> 6;
  const int64_t base = static_cast<int64_t>(line);

  for (int distance = 1; distance <= degree; ++distance) {
    const int64_t candidate_signed = base +
        static_cast<int64_t>(stride) * static_cast<int64_t>(distance);
    if (candidate_signed < 0) break;
    const uint64_t candidate = static_cast<uint64_t>(candidate_signed);
    if ((candidate >> 6) != page) break;
    if (is_tracked(candidate)) continue;

    if (prefetch_line(candidate << 6, 1) == 0) break;
    remember_request(candidate);
    ++issued_count;
  }

  if (issued_count > 60000U) {
    issued_count >>= 1;
    useful_count >>= 1;
  }
}
} // namespace

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(track_table, 0, sizeof(track_table));
  issued_count = 0;
  useful_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  if (useful_prefetch && useful_count < 0xffffffffU)
    ++useful_count;

  const uint64_t line = addr >> 6;
  IpEntry &entry = ip_table[ip_index(ip)];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.confidence = 0;
    entry.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(entry.last_line);
  entry.last_line = line;
  if (difference == 0 || difference > MAX_STRIDE || difference < -MAX_STRIDE)
    return;

  const int32_t stride = static_cast<int32_t>(difference);
  if (stride == entry.stride) {
    if (entry.confidence < 3) ++entry.confidence;
  } else {
    entry.stride = stride;
    entry.confidence = 0;
  }

  // One repeated observation confirms the stride, matching the reference's
  // warm-up behavior before issuing its first prediction.
  if (entry.confidence >= 1)
    issue_stride(line, entry.stride, choose_degree(entry.confidence));
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry &old = track_table[track_index(evicted_line)];
    if (old.state != 0 && old.line == evicted_line) old.state = 0;
  }

  const uint64_t line = addr >> 6;
  TrackEntry &entry = track_table[track_index(line)];
  if (entry.state != 0 && entry.line == line) entry.state = 2;
}