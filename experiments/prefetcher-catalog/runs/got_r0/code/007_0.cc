#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned TRACK_ENTRIES = 1024;
constexpr int MAX_STRIDE = 512;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t issued;
  uint16_t useful;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t owner;
  uint16_t signature;
  uint8_t state; // 0 empty, 1 requested, 2 resident, 3 already useful
};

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

unsigned ip_index(uint64_t ip) {
  return static_cast<unsigned>(mix64(ip >> 2) % IP_ENTRIES);
}

unsigned track_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line) % TRACK_ENTRIES);
}

uint16_t ip_signature(uint64_t ip) {
  return static_cast<uint16_t>(mix64(ip) >> 32);
}

bool tracked(uint64_t line) {
  const TrackEntry &e = track_table[track_index(line)];
  return e.state != 0 && e.line == line;
}

void remember(uint64_t line, unsigned owner, uint64_t ip) {
  TrackEntry &e = track_table[track_index(line)];
  e.line = line;
  e.owner = static_cast<uint16_t>(owner);
  e.signature = ip_signature(ip);
  e.state = 1;
}

int degree_for(const IpEntry &e) {
  if (e.issued < 8) return 2;
  if (static_cast<uint32_t>(e.useful) * 100U >=
      static_cast<uint32_t>(e.issued) * 60U) return 5;
  if (static_cast<uint32_t>(e.useful) * 100U >=
      static_cast<uint32_t>(e.issued) * 40U) return 3;
  return 1;
}

void issue_stride(uint64_t line, int32_t stride, int degree,
                  unsigned owner, uint64_t ip, IpEntry &entry) {
  const uint64_t page = line >> 6;
  const int64_t base = static_cast<int64_t>(line);

  for (int d = 1; d <= degree; ++d) {
    const int64_t candidate_signed = base +
        static_cast<int64_t>(stride) * static_cast<int64_t>(d);
    if (candidate_signed < 0) break;
    const uint64_t candidate = static_cast<uint64_t>(candidate_signed);
    if ((candidate >> 6) != page) break;
    if (tracked(candidate)) continue;

    if (prefetch_line(candidate << 6, 1) == 0) break;
    remember(candidate, owner, ip);
    if (entry.issued == 65535) {
      entry.issued >>= 1;
      entry.useful >>= 1;
    }
    ++entry.issued;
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
  TrackEntry &used = track_table[track_index(line)];
  if (useful_prefetch && used.state != 0 && used.line == line &&
      used.state != 3) {
    const unsigned owner = used.owner;
    IpEntry &origin = ip_table[owner];
    if (origin.valid && ip_signature(origin.tag) == used.signature) {
      if (origin.useful == 65535) {
        origin.issued >>= 1;
        origin.useful >>= 1;
      }
      ++origin.useful;
    }
    used.state = 3;
  }

  const unsigned index = ip_index(ip);
  IpEntry &entry = ip_table[index];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.stride = 0;
    entry.issued = 0;
    entry.useful = 0;
    entry.confidence = 0;
    entry.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(entry.last_line);
  entry.last_line = line;
  if (difference == 0 || difference > MAX_STRIDE ||
      difference < -MAX_STRIDE)
    return;

  const int32_t stride = static_cast<int32_t>(difference);
  if (stride == entry.stride) {
    if (entry.confidence < 3) ++entry.confidence;
  } else {
    entry.stride = stride;
    entry.confidence = 0;
  }

  if (entry.confidence >= 1)
    issue_stride(line, entry.stride, degree_for(entry), index, ip, entry);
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
  TrackEntry &filled = track_table[track_index(line)];
  if (filled.state != 0 && filled.line == line && filled.state != 3)
    filled.state = 2;
}