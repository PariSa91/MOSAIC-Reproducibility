#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 16;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t IP_ENTRIES = 128;

// flags: bit 0 valid, bit 1 resident, bit 2 waiting for a demand return,
// bit 3 prefetch request accepted and awaiting its fill.
struct TimingRecord {
  uint64_t tag_plus_one;
  uint32_t last_evict_fill;
  uint16_t interval;
  uint8_t confidence;
  uint8_t flags;
};
static_assert(sizeof(TimingRecord) == 16, "timing record layout");

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint32_t state; // bit 0 valid
};

TimingRecord records[NUM_RECORDS];
uint32_t set_fill_count[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
uint32_t scan_cursor;

uint64_t mix(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

uint32_t record_index(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  return set * RECORDS_PER_SET +
         (static_cast<uint32_t>(mix(line >> 6)) & (RECORDS_PER_SET - 1));
}

TimingRecord *find_record(uint64_t line) {
  TimingRecord &r = records[record_index(line)];
  if ((r.flags & 1) && r.tag_plus_one == line + 1) return &r;
  return nullptr;
}

TimingRecord &get_record(uint64_t line) {
  TimingRecord &r = records[record_index(line)];
  if (!(r.flags & 1) || r.tag_plus_one != line + 1) {
    memset(&r, 0, sizeof(r));
    r.tag_plus_one = line + 1;
    r.flags = 1;
  }
  return r;
}

void train_return(TimingRecord &r, uint32_t set) {
  const uint32_t elapsed = set_fill_count[set] - r.last_evict_fill;
  const uint32_t observed = std::max<uint32_t>(1, std::min<uint32_t>(65535, elapsed));
  if (r.interval == 0) {
    r.interval = static_cast<uint16_t>(observed);
    r.confidence = 1;
  } else {
    const uint32_t old = r.interval;
    const uint32_t diff = observed > old ? observed - old : old - observed;
    const uint32_t tolerance = std::max<uint32_t>(2, old / 3);
    if (diff <= tolerance) {
      if (r.confidence < 3) ++r.confidence;
    } else if (r.confidence > 0) {
      --r.confidence;
    }
    const uint32_t updated = std::max<uint32_t>(1, std::min<uint32_t>(65535, (old + observed + 1) / 2));
    r.interval = static_cast<uint16_t>(updated);
  }
  r.flags &= static_cast<uint8_t>(~4); // This eviction has now had its return.
}

void consider_set(uint32_t set) {
  const uint32_t base = set * RECORDS_PER_SET;
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    TimingRecord &r = records[base + i];
    if (!(r.flags & 1) || !(r.flags & 4) || (r.flags & 2) || (r.flags & 8) ||
        r.interval == 0 || r.confidence < 2)
      continue;

    const uint64_t line = r.tag_plus_one - 1;
    const uint32_t line_set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
    const uint32_t elapsed = set_fill_count[line_set] - r.last_evict_fill;
    const uint32_t interval = r.interval;
    // Start early enough to cover variable L2/LLC/memory latency, but only
    // inside the predicted re-entry window so uncertain stale records go quiet.
    const uint32_t lead = std::max<uint32_t>(2, std::min<uint32_t>(12, interval / 3));
    if (elapsed >= interval || elapsed + lead < interval) continue;

    if (prefetch_line(line << 6, 1) != 0) r.flags |= 8;
  }
}

void issue_ip_stride(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[static_cast<uint32_t>(mix(ip)) & (IP_ENTRIES - 1)];
  if (!(e.state & 1) || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.state = 1;
    return;
  }

  const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (delta != 0 && delta >= -32768 && delta <= 32768) {
    if (delta == e.stride) {
      // Conservative support for accesses without a useful timing record.
      for (int d = 1; d <= 2; ++d) {
        const int64_t candidate = static_cast<int64_t>(line) + delta * d;
        if (candidate < 0) break;
        const uint64_t pf_line = static_cast<uint64_t>(candidate);
        if ((pf_line >> 6) != (line >> 6)) break;
        prefetch_line(pf_line << 6, 1);
      }
    }
    e.stride = static_cast<int32_t>(delta);
  }
  e.last_line = line;
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(ip_table, 0, sizeof(ip_table));
  scan_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)useful_prefetch;
  (void)type;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  TimingRecord *r = find_record(line);

  if (r != nullptr) {
    if (r->flags & 4) train_return(*r, set);
    if (cache_hit) r->flags |= 2;
  }

  // Check the accessed set immediately and rotate through other sets so an
  // upcoming re-entry can be scheduled even when that set is not accessed now.
  consider_set(set);
  for (int i = 0; i < 4; ++i) {
    const uint32_t other = scan_cursor++ & (NUM_SETS - 1);
    if (other != set) consider_set(other);
  }

  issue_ip_stride(line, ip);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= static_cast<int>(NUM_SETS)) return;

  ++set_fill_count[static_cast<uint32_t>(set)];
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TimingRecord &old = get_record(evicted_line);
    old.last_evict_fill = set_fill_count[static_cast<uint32_t>(set)];
    old.flags = static_cast<uint8_t>((old.flags | 4) & ~2);
    // A previous request is no longer outstanding once the line has been
    // displaced; retained interval/confidence continue learning across cycles.
    old.flags &= static_cast<uint8_t>(~8);
  }

  const uint64_t line = addr >> 6;
  TimingRecord &incoming = get_record(line);
  incoming.flags |= 2;
  incoming.flags &= static_cast<uint8_t>(~8);
  // Keep the return timer alive across a prefetch fill: the useful event is
  // the demand return, not merely the arrival of the prefetched line.
  if (!prefetch) incoming.flags &= static_cast<uint8_t>(~8);
}