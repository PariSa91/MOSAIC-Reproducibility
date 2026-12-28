#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 16;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t IP_ENTRIES = 256;

// flags: valid, resident, awaiting return, request pending, prefetched,
// used-prefetch, late-event-already-counted.
struct TimingRecord {
  uint64_t tag_plus_one;
  uint32_t last_evict_clock;
  uint16_t interval;
  uint8_t confidence;
  uint8_t flags;
};
static_assert(sizeof(TimingRecord) == 16, "timing record layout");

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint32_t state;
};

TimingRecord records[NUM_RECORDS];
uint8_t lead_units[NUM_RECORDS];
uint32_t set_clock[NUM_SETS];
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
  const uint32_t index = record_index(line);
  TimingRecord &r = records[index];
  if (!(r.flags & 1) || r.tag_plus_one != line + 1) {
    memset(&r, 0, sizeof(r));
    lead_units[index] = 0;
    r.tag_plus_one = line + 1;
    r.flags = 1;
  }
  return r;
}

void train_return(TimingRecord &r, uint32_t set) {
  const uint32_t elapsed = set_clock[set] - r.last_evict_clock;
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
    // Adapt more quickly to changed reuse intervals than a long running mean.
    r.interval = static_cast<uint16_t>(std::max<uint32_t>(
        1, std::min<uint32_t>(65535, (old + 2 * observed + 1) / 3)));
  }
  const uint32_t idx = static_cast<uint32_t>(&r - records);
  if (lead_units[idx] == 0)
    lead_units[idx] = static_cast<uint8_t>(std::max<uint32_t>(4, std::min<uint32_t>(48, r.interval / 2)));
  r.flags &= static_cast<uint8_t>(~4); // This eviction has had its demand return.
}

bool issue_timed_candidate(uint32_t accessed_set) {
  TimingRecord *best = nullptr;
  uint32_t best_index = 0;
  uint32_t best_slack = UINT32_MAX;

  // Search the active set plus a rotating sample of other sets. Select only
  // the closest eligible predicted return, avoiding a burst of stale requests.
  for (uint32_t n = 0; n < 5; ++n) {
    const uint32_t set = n == 0 ? accessed_set : (scan_cursor++ & (NUM_SETS - 1));
    const uint32_t base = set * RECORDS_PER_SET;
    for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
      TimingRecord &r = records[base + i];
      if (!(r.flags & 1) || !(r.flags & 4) || (r.flags & (2 | 8)) ||
          r.interval == 0 || r.confidence < 2)
        continue;
      const uint64_t line = r.tag_plus_one - 1;
      const uint32_t line_set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
      const uint32_t elapsed = set_clock[line_set] - r.last_evict_clock;
      if (elapsed >= r.interval) continue;
      uint32_t lead = lead_units[base + i];
      if (lead == 0) lead = std::max<uint32_t>(4, r.interval / 2);
      lead = std::min<uint32_t>(lead, r.interval);
      if (elapsed + lead < r.interval) continue;
      const uint32_t slack = r.interval - elapsed;
      if (slack < best_slack) {
        best = &r;
        best_index = base + i;
        best_slack = slack;
      }
    }
  }

  if (best == nullptr) return false;
  const uint64_t line = best->tag_plus_one - 1;
  if (prefetch_line(line << 6, 1) != 0) {
    best->flags |= 8;
    best->flags &= static_cast<uint8_t>(~64);
  }
  (void)best_index;
  // An eligible timing prediction takes priority even if the request is refused;
  // do not compound pressure with a fallback request on the same load.
  return true;
}

bool issue_ip_stride(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[static_cast<uint32_t>(mix(ip)) & (IP_ENTRIES - 1)];
  if (!(e.state & 1) || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.state = 1;
    return false;
  }

  const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  bool attempted = false;
  if (delta != 0 && delta >= -32768 && delta <= 32768) {
    if (delta == e.stride) {
      for (int d = 1; d <= 2; ++d) {
        const int64_t candidate = static_cast<int64_t>(line) + delta * d;
        if (candidate < 0) break;
        const uint64_t pf_line = static_cast<uint64_t>(candidate);
        if ((pf_line >> 6) != (line >> 6)) break;
        if (prefetch_line(pf_line << 6, 1) != 0) attempted = true;
      }
    }
    e.stride = static_cast<int32_t>(delta);
  }
  e.last_line = line;
  return attempted;
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(lead_units, 0, sizeof(lead_units));
  memset(set_clock, 0, sizeof(set_clock));
  memset(ip_table, 0, sizeof(ip_table));
  scan_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  TimingRecord *r = find_record(line);

  if (r != nullptr) {
    const uint32_t idx = static_cast<uint32_t>(r - records);
    if (r->flags & 4) train_return(*r, set);
    if (cache_hit) r->flags |= 2;

    if ((r->flags & 8) && !cache_hit && !(r->flags & 64)) {
      // A demand arriving before the accepted request is a late prediction.
      if (lead_units[idx] < 64) ++lead_units[idx];
      r->flags |= 64;
    }
    if (useful_prefetch) {
      r->flags |= 32;
      if (lead_units[idx] > 4) --lead_units[idx];
    }
  }

  const bool timed_attempt = issue_timed_candidate(set);
  // Use stride as support for accesses without a ready, learned return timer;
  // it does not compete with an eligible per-line timing decision.
  if (!timed_attempt && (r == nullptr || r->interval == 0 || r->confidence < 2))
    issue_ip_stride(line, ip);
  else {
    // Keep PC history current even when the timing mechanism owns this decision.
    IpEntry &e = ip_table[static_cast<uint32_t>(mix(ip)) & (IP_ENTRIES - 1)];
    if (!(e.state & 1) || e.tag != ip) {
      e.tag = ip; e.last_line = line; e.stride = 0; e.state = 1;
    } else {
      const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
      if (delta != 0 && delta >= -32768 && delta <= 32768) e.stride = static_cast<int32_t>(delta);
      e.last_line = line;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= static_cast<int>(NUM_SETS)) return;

  // Demand fills carry most of the set-pressure signal. Prefetch fills still
  // count, but at one quarter weight, reducing feedback from our own requests.
  set_clock[static_cast<uint32_t>(set)] += prefetch ? 1u : 4u;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TimingRecord &old = get_record(evicted_line);
    const uint32_t idx = static_cast<uint32_t>(&old - records);
    if ((old.flags & 16) && !(old.flags & 32)) {
      if (old.confidence > 0) --old.confidence;
      lead_units[idx] = lead_units[idx] > 2 ? static_cast<uint8_t>(lead_units[idx] - 2) : 4;
    }
    old.last_evict_clock = set_clock[static_cast<uint32_t>(set)];
    old.flags = static_cast<uint8_t>((old.flags | 4) & ~(2 | 8 | 16 | 32 | 64));
  }

  const uint64_t line = addr >> 6;
  TimingRecord &incoming = get_record(line);
  incoming.flags |= 2;
  incoming.flags &= static_cast<uint8_t>(~8);
  incoming.flags &= static_cast<uint8_t>(~64);
  if (prefetch) {
    incoming.flags = static_cast<uint8_t>((incoming.flags | 16) & ~32);
  } else {
    incoming.flags &= static_cast<uint8_t>(~(16 | 32));
  }
}