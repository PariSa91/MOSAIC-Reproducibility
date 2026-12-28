#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 16;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t IP_ENTRIES = 256;

// flags: valid, resident, evicted/awaiting return, request outstanding,
// prefetched fill not yet known useful.
struct TimingRecord {
  uint64_t tag_plus_one;
  uint32_t last_evict_fill;
  uint32_t retry_until;
  uint16_t interval;
  uint8_t confidence;
  uint8_t flags;
};

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint32_t valid;
};

struct ReturnCandidate {
  TimingRecord *record;
  uint64_t line;
  uint32_t remaining;
  uint32_t set;
};

TimingRecord records[NUM_RECORDS];
uint32_t set_fill_count[NUM_SETS];
uint8_t set_lead[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
uint32_t scan_cursor;
uint32_t demand_clock;
uint32_t global_retry_until;
uint8_t refusal_backoff;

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

bool deadline_reached(uint32_t now, uint32_t deadline) {
  return static_cast<int32_t>(now - deadline) >= 0;
}

void note_late(uint32_t set) {
  const uint32_t next = static_cast<uint32_t>(set_lead[set]) + 4;
  set_lead[set] = static_cast<uint8_t>(next > 48 ? 48 : next);
}

void note_useful(uint32_t set) {
  // A timely useful prefetch is evidence that the current lead was sufficient.
  if (set_lead[set] > 8) --set_lead[set];
  if (refusal_backoff > 1) --refusal_backoff;
}

void note_unused(uint32_t set) {
  // Unused fills suggest reducing how early the predictor starts fetching.
  if (set_lead[set] > 6) {
    const uint32_t next = static_cast<uint32_t>(set_lead[set]) - 2;
    set_lead[set] = static_cast<uint8_t>(next < 6 ? 6 : next);
  }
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
      r.interval = static_cast<uint16_t>((3 * old + observed + 2) / 4);
    } else {
      if (r.confidence > 0) --r.confidence;
      r.interval = static_cast<uint16_t>((old + 3 * observed + 2) / 4);
    }
  }
  r.flags &= static_cast<uint8_t>(~4);
}

bool candidate_is_present_or_pending(uint64_t line) {
  TimingRecord *r = find_record(line);
  return r != nullptr && (r->flags & (2 | 8)) != 0;
}

bool best_return_candidate(uint32_t accessed_set, ReturnCandidate &best) {
  bool found = false;
  // Search a rotating group of sets plus the accessed set. Rotation spreads
  // the search cost while allowing candidates from every set to be considered.
  for (uint32_t pass = 0; pass < 17; ++pass) {
    uint32_t set;
    if (pass == 0) {
      set = accessed_set;
    } else {
      set = (scan_cursor + pass - 1) & (NUM_SETS - 1);
      if (set == accessed_set) continue;
    }

    const uint32_t base = set * RECORDS_PER_SET;
    for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
      TimingRecord &r = records[base + i];
      if (!(r.flags & 1) || !(r.flags & 4) || (r.flags & (2 | 8)) ||
          r.interval == 0 || r.confidence < 2 ||
          !deadline_reached(demand_clock, r.retry_until))
        continue;

      const uint32_t elapsed = set_fill_count[set] - r.last_evict_fill;
      if (elapsed >= r.interval) continue;
      const uint32_t remaining = static_cast<uint32_t>(r.interval) - elapsed;
      if (remaining > set_lead[set]) continue;

      if (!found || remaining < best.remaining) {
        best.record = &r;
        best.line = r.tag_plus_one - 1;
        best.remaining = remaining;
        best.set = set;
        found = true;
      }
    }
  }
  scan_cursor = (scan_cursor + 16) & (NUM_SETS - 1);
  return found;
}

bool update_ip_stride(uint64_t line, uint64_t ip, int32_t &predicted_stride) {
  IpEntry &e = ip_table[static_cast<uint32_t>(mix(ip)) & (IP_ENTRIES - 1)];
  predicted_stride = 0;
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.valid = 1;
    return false;
  }

  const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  bool ready = false;
  if (delta != 0 && delta >= -32768 && delta <= 32768) {
    if (delta == e.stride) {
      predicted_stride = static_cast<int32_t>(delta);
      ready = true;
    }
    e.stride = static_cast<int32_t>(delta);
  }
  e.last_line = line;
  return ready;
}

bool try_request(uint64_t line, TimingRecord *record) {
  if (!deadline_reached(demand_clock, global_retry_until)) return false;
  if (candidate_is_present_or_pending(line)) return false;

  if (prefetch_line(line << 6, 1) == 0) {
    if (record != nullptr) record->retry_until = demand_clock + 8;
    if (refusal_backoff < 16) {
      refusal_backoff = refusal_backoff < 2 ? 2 :
                        static_cast<uint8_t>(std::min<uint32_t>(16, refusal_backoff * 2));
    }
    global_retry_until = demand_clock + refusal_backoff;
    return false;
  }

  global_retry_until = demand_clock;
  if (refusal_backoff > 1) --refusal_backoff;
  if (record != nullptr) {
    record->flags |= 8;
    record->flags &= static_cast<uint8_t>(~4);
  } else {
    get_record(line).flags |= 8;
  }
  return true;
}

bool issue_stride_fallback(uint64_t line, int32_t stride) {
  for (int d = 1; d <= 3; ++d) {
    const int64_t signed_candidate = static_cast<int64_t>(line) +
                                     static_cast<int64_t>(stride) * d;
    if (signed_candidate < 0) break;
    const uint64_t candidate = static_cast<uint64_t>(signed_candidate);
    if ((candidate >> 6) != (line >> 6)) break;
    if (candidate_is_present_or_pending(candidate)) continue;
    return try_request(candidate, nullptr);
  }
  return false;
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(ip_table, 0, sizeof(ip_table));
  for (uint32_t i = 0; i < NUM_SETS; ++i) set_lead[i] = 12;
  scan_cursor = 0;
  demand_clock = 0;
  global_retry_until = 0;
  refusal_backoff = 1;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++demand_clock;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  TimingRecord *r = find_record(line);

  if (r != nullptr) {
    if (r->flags & 4) train_return(*r, set);
    if ((r->flags & 8) && !cache_hit) note_late(set);
    if (useful_prefetch) {
      note_useful(set);
      r->flags &= static_cast<uint8_t>(~(16 | 8));
    }
    if (cache_hit) r->flags |= 2;
  }

  int32_t stride = 0;
  const bool stride_ready = update_ip_stride(line, ip, stride);

  ReturnCandidate candidate;
  if (best_return_candidate(set, candidate)) {
    if (try_request(candidate.line, candidate.record)) return;
    // A refusal applies global backoff; do not immediately replace the refused
    // request with another request on this same demand access.
    if (!deadline_reached(demand_clock, global_retry_until)) return;
  }

  if (stride_ready) issue_stride_fallback(line, stride);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= static_cast<int>(NUM_SETS)) return;
  const uint32_t fill_set = static_cast<uint32_t>(set);
  ++set_fill_count[fill_set];

  if (evicted_addr != 0) {
    const uint64_t victim_line = evicted_addr >> 6;
    TimingRecord &old = get_record(victim_line);
    if (old.flags & 16) note_unused(fill_set);
    old.last_evict_fill = set_fill_count[fill_set];
    old.flags = static_cast<uint8_t>((old.flags | 4) & ~(2 | 8 | 16));
  }

  const uint64_t line = addr >> 6;
  TimingRecord &incoming = get_record(line);
  incoming.flags |= 2;
  incoming.flags &= static_cast<uint8_t>(~(4 | 8 | 16));
  if (prefetch) incoming.flags |= 16;
}