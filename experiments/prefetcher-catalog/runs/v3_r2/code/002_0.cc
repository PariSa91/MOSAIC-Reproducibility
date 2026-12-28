#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 16;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t IP_ENTRIES = 256;

// flags: valid, resident, evicted-awaiting-return, request-pending,
// prefetched-line-resident
constexpr uint8_t VALID = 1, RESIDENT = 2, EVICTED = 4;
constexpr uint8_t PENDING = 8, PF_RESIDENT = 16;

struct TimingRecord {
  uint64_t tag_plus_one;
  uint32_t last_evict_fill;
  uint16_t interval;
  uint16_t lead;
  uint8_t confidence;
  uint8_t flags;
};
static_assert(sizeof(TimingRecord) == 16, "record layout");

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint32_t valid;
};

TimingRecord records[NUM_RECORDS];
uint32_t demand_fill_count[NUM_SETS];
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
  return ((r.flags & VALID) && r.tag_plus_one == line + 1) ? &r : nullptr;
}

TimingRecord &get_record(uint64_t line) {
  TimingRecord &r = records[record_index(line)];
  if (!(r.flags & VALID) || r.tag_plus_one != line + 1) {
    memset(&r, 0, sizeof(r));
    r.tag_plus_one = line + 1;
    r.flags = VALID;
  }
  return r;
}

uint16_t clamp_lead(uint32_t lead, uint32_t interval) {
  const uint32_t upper = std::max<uint32_t>(4, std::min<uint32_t>(64, interval / 2 + 1));
  return static_cast<uint16_t>(std::max<uint32_t>(2, std::min<uint32_t>(upper, lead)));
}

void train_return(TimingRecord &r, uint32_t set) {
  const uint32_t elapsed = demand_fill_count[set] - r.last_evict_fill;
  const uint32_t observed = std::max<uint32_t>(1, std::min<uint32_t>(65535, elapsed));
  if (r.interval == 0) {
    r.interval = static_cast<uint16_t>(observed);
    r.confidence = 1;
    r.lead = clamp_lead(std::max<uint32_t>(6, observed / 3), observed);
  } else {
    const uint32_t old = r.interval;
    const uint32_t diff = observed > old ? observed - old : old - observed;
    const uint32_t tolerance = std::max<uint32_t>(2, old / 3);
    if (diff <= tolerance) {
      if (r.confidence < 3) ++r.confidence;
      r.interval = static_cast<uint16_t>((3 * old + observed + 2) / 4);
    } else {
      if (r.confidence > 0) --r.confidence;
      // Adapt more quickly when the set's demand pressure has changed.
      r.interval = static_cast<uint16_t>((old + observed + 1) / 2);
    }
    r.lead = clamp_lead(r.lead ? r.lead : std::max<uint32_t>(6, r.interval / 3), r.interval);
  }
  r.flags &= static_cast<uint8_t>(~EVICTED);
}

// Consider one set and make at most one attempt per operate call.
bool consider_set(uint32_t set) {
  const uint32_t base = set * RECORDS_PER_SET;
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    TimingRecord &r = records[base + i];
    if (!(r.flags & VALID) || !(r.flags & EVICTED) ||
        (r.flags & (RESIDENT | PENDING)) || r.interval == 0 || r.confidence < 2)
      continue;

    const uint64_t line = r.tag_plus_one - 1;
    const uint32_t line_set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
    const uint32_t elapsed = demand_fill_count[line_set] - r.last_evict_fill;
    const uint32_t lead = clamp_lead(r.lead, r.interval);
    // Schedule before the predicted return; tolerate modest scan granularity
    // without repeatedly issuing stale predictions.
    if (elapsed + lead < r.interval || elapsed > r.interval + lead / 2) continue;

    if (prefetch_line(line << 6, 1) != 0) r.flags |= PENDING;
    return true; // An attempted timing request takes priority over fallback.
  }
  return false;
}

void issue_ip_stride(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[static_cast<uint32_t>(mix(ip)) & (IP_ENTRIES - 1)];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.valid = 1;
    return;
  }

  const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (delta != 0 && delta >= -32768 && delta <= 32768) {
    if (delta == e.stride) {
      const int64_t candidate = static_cast<int64_t>(line) + delta;
      if (candidate >= 0) {
        const uint64_t next = static_cast<uint64_t>(candidate);
        if ((next >> 6) == (line >> 6)) prefetch_line(next << 6, 1);
      }
    }
    e.stride = static_cast<int32_t>(delta);
  }
  e.last_line = line;
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(demand_fill_count, 0, sizeof(demand_fill_count));
  memset(ip_table, 0, sizeof(ip_table));
  scan_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  TimingRecord *r = find_record(line);

  if (r != nullptr) {
    if (r->flags & EVICTED) {
      if (!cache_hit && (r->flags & PENDING)) {
        // The predicted return beat the fill: move the next request earlier.
        const uint32_t step = std::max<uint32_t>(2, r->interval / 8);
        r->lead = clamp_lead(static_cast<uint32_t>(r->lead) + step, r->interval);
      }
      train_return(*r, set);
      r->flags &= static_cast<uint8_t>(~PENDING);
    }
    if (cache_hit) {
      r->flags |= RESIDENT;
      r->flags &= static_cast<uint8_t>(~EVICTED);
      if (useful_prefetch && r->interval != 0) {
        // A timely useful fill permits a slightly later, less wasteful issue.
        const uint32_t step = std::max<uint32_t>(1, r->interval / 16);
        r->lead = clamp_lead(r->lead > step ? r->lead - step : 2, r->interval);
      }
      r->flags &= static_cast<uint8_t>(~PF_RESIDENT);
    }
  }

  bool attempted = consider_set(set);
  for (int i = 0; i < 4 && !attempted; ++i) {
    const uint32_t other = scan_cursor++ & (NUM_SETS - 1);
    if (other != set) attempted = consider_set(other);
  }

  // Stride is a low-pressure cold-start fallback, not a competing main rule.
  if (!attempted) issue_ip_stride(line, ip);
  else {
    // Keep the stride history current even when timing prefetching took priority.
    IpEntry &e = ip_table[static_cast<uint32_t>(mix(ip)) & (IP_ENTRIES - 1)];
    if (!e.valid || e.tag != ip) {
      e.tag = ip; e.last_line = line; e.stride = 0; e.valid = 1;
    } else {
      const int64_t d = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
      if (d != 0 && d >= -32768 && d <= 32768) e.stride = static_cast<int32_t>(d);
      e.last_line = line;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= static_cast<int>(NUM_SETS)) return;
  const uint32_t s = static_cast<uint32_t>(set);

  // Exclude this prefetcher's own fills from the pressure clock, preventing
  // speculative traffic from shifting the return predictions that caused it.
  if (!prefetch) ++demand_fill_count[s];

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    TimingRecord &old = get_record(old_line);
    if (old.flags & PF_RESIDENT) {
      // An unused prefetched resident was displaced; avoid issuing as early
      // on its next predicted cycle.
      if (old.interval != 0) {
        const uint32_t step = std::max<uint32_t>(1, old.interval / 12);
        old.lead = clamp_lead(old.lead > step ? old.lead - step : 2, old.interval);
      }
    }
    old.last_evict_fill = demand_fill_count[s];
    old.flags = static_cast<uint8_t>((old.flags | EVICTED) & ~(RESIDENT | PENDING | PF_RESIDENT));
  }

  const uint64_t line = addr >> 6;
  TimingRecord &incoming = get_record(line);
  incoming.flags = static_cast<uint8_t>((incoming.flags | RESIDENT) & ~(EVICTED | PENDING | PF_RESIDENT));
  if (prefetch) incoming.flags |= PF_RESIDENT;
}