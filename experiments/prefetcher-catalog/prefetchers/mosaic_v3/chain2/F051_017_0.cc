#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 16;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t IP_ENTRIES = 256;

struct TimingRecord {
  uint64_t line;
  uint32_t last_evict_fill;
  uint32_t last_touch;
  uint32_t retry_until;
  uint32_t issue_fill;
  uint32_t issue_clock;
  uint16_t interval;
  uint8_t confidence;
  uint8_t trust;
  uint8_t lead;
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

constexpr uint8_t VALID = 1;
constexpr uint8_t RESIDENT = 2;
constexpr uint8_t EVICTED = 4;
constexpr uint8_t OUTSTANDING = 8;
constexpr uint8_t PREFETCHED = 16;
constexpr uint8_t LATE_SEEN = 32;

TimingRecord records[NUM_RECORDS];
uint32_t set_fill_count[NUM_SETS];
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

uint32_t line_set(uint64_t line) {
  return static_cast<uint32_t>(line) & (NUM_SETS - 1);
}

bool deadline_reached(uint32_t now, uint32_t deadline) {
  return static_cast<int32_t>(now - deadline) >= 0;
}

TimingRecord *find_record(uint64_t line) {
  const uint32_t base = line_set(line) * RECORDS_PER_SET;
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    TimingRecord &r = records[base + i];
    if ((r.flags & VALID) && r.line == line) return &r;
  }
  return nullptr;
}

int replacement_score(const TimingRecord &r) {
  if (!(r.flags & VALID)) return -1;
  int score = static_cast<int>(r.confidence) * 12 +
              static_cast<int>(r.trust) * 4;
  if (r.flags & EVICTED) score += 12;
  if (r.flags & OUTSTANDING) score += 10;
  if (r.flags & RESIDENT) score += 4;
  if (r.flags & PREFETCHED) score += 1;
  return score;
}

TimingRecord &get_record(uint64_t line) {
  const uint32_t base = line_set(line) * RECORDS_PER_SET;
  TimingRecord *victim = &records[base];
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    TimingRecord &r = records[base + i];
    if ((r.flags & VALID) && r.line == line) return r;
    if (!(r.flags & VALID)) {
      victim = &r;
      break;
    }
    const int candidate_score = replacement_score(r);
    const int victim_score = replacement_score(*victim);
    const uint32_t candidate_age = demand_clock - r.last_touch;
    const uint32_t victim_age = demand_clock - victim->last_touch;
    if (candidate_score < victim_score ||
        (candidate_score == victim_score && candidate_age > victim_age))
      victim = &r;
  }
  memset(victim, 0, sizeof(*victim));
  victim->line = line;
  victim->last_touch = demand_clock;
  victim->lead = 24;
  victim->flags = VALID;
  return *victim;
}

void reward_useful(TimingRecord &r) {
  if (r.trust < 7) ++r.trust;
  if (r.lead > 10) --r.lead;
  if (refusal_backoff > 1) --refusal_backoff;
}

void penalize_unused(TimingRecord &r) {
  r.trust = r.trust > 2 ? static_cast<uint8_t>(r.trust - 2) : 0;
  if (r.confidence > 0) --r.confidence;
  if (r.lead > 8) {
    const uint32_t next = static_cast<uint32_t>(r.lead) - 4;
    r.lead = static_cast<uint8_t>(next < 8 ? 8 : next);
  }
}

void note_late(TimingRecord &r) {
  // Use observed fill progress when available; otherwise make a bounded
  // per-request adjustment rather than repeatedly reacting to the same miss.
  const uint32_t set = line_set(r.line);
  const uint32_t fills_since_issue = set_fill_count[set] - r.issue_fill;
  const uint32_t increment = std::max<uint32_t>(12, fills_since_issue + 8);
  const uint32_t next = static_cast<uint32_t>(r.lead) + increment;
  r.lead = static_cast<uint8_t>(std::min<uint32_t>(64, next));
  r.flags |= LATE_SEEN;
}

void train_return(TimingRecord &r, uint32_t set) {
  const uint32_t elapsed = set_fill_count[set] - r.last_evict_fill;
  const uint32_t observed = std::max<uint32_t>(1, std::min<uint32_t>(65535, elapsed));
  if (r.interval == 0) {
    r.interval = static_cast<uint16_t>(observed);
    r.confidence = 1;
    if (r.trust < 1) r.trust = 1;
  } else {
    const uint32_t old = r.interval;
    const uint32_t diff = observed > old ? observed - old : old - observed;
    const uint32_t tolerance = std::max<uint32_t>(2, old / 3);
    if (diff <= tolerance) {
      if (r.confidence < 7) ++r.confidence;
      r.trust = static_cast<uint8_t>(std::min<uint32_t>(7, r.trust + 2));
      r.interval = static_cast<uint16_t>((3 * old + observed + 2) / 4);
    } else {
      if (r.confidence > 0) --r.confidence;
      if (r.trust > 0) --r.trust;
      r.interval = static_cast<uint16_t>((old + 3 * observed + 2) / 4);
    }
  }
  r.flags &= static_cast<uint8_t>(~EVICTED);
}

bool candidate_is_present_or_pending(uint64_t line) {
  TimingRecord *r = find_record(line);
  return r != nullptr && (r->flags & (RESIDENT | OUTSTANDING)) != 0;
}

bool best_return_candidate(uint32_t accessed_set, ReturnCandidate &best) {
  bool found = false;
  for (uint32_t pass = 0; pass < 25; ++pass) {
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
      if (!(r.flags & VALID) || !(r.flags & EVICTED) ||
          (r.flags & (RESIDENT | OUTSTANDING)) || r.interval == 0 ||
          r.confidence < 2 || r.trust < 2 ||
          !deadline_reached(demand_clock, r.retry_until))
        continue;

      const uint32_t elapsed = set_fill_count[set] - r.last_evict_fill;
      if (elapsed >= r.interval) continue;
      const uint32_t remaining = static_cast<uint32_t>(r.interval) - elapsed;
      if (remaining > r.lead) continue;

      if (!found || remaining < best.remaining) {
        best.record = &r;
        best.line = r.line;
        best.remaining = remaining;
        best.set = set;
        found = true;
      }
    }
  }
  scan_cursor = (scan_cursor + 8) & (NUM_SETS - 1);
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
  if (record == nullptr) record = &get_record(line);
  record->flags |= OUTSTANDING;
  record->flags &= static_cast<uint8_t>(~LATE_SEEN);
  record->issue_fill = set_fill_count[line_set(line)];
  record->issue_clock = demand_clock;
  return true;
}

void issue_stride_fallback(uint64_t line, int32_t stride) {
  for (int d = 1; d <= 3; ++d) {
    const int64_t signed_candidate = static_cast<int64_t>(line) +
                                     static_cast<int64_t>(stride) * d;
    if (signed_candidate < 0) break;
    const uint64_t candidate = static_cast<uint64_t>(signed_candidate);
    if ((candidate >> 6) != (line >> 6)) break;
    if (candidate_is_present_or_pending(candidate)) continue;
    if (!try_request(candidate, nullptr)) break;
  }
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(ip_table, 0, sizeof(ip_table));
  scan_cursor = 0;
  demand_clock = 0;
  global_retry_until = 0;
  refusal_backoff = 1;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++demand_clock;
  const uint64_t line = addr >> 6;
  const uint32_t set = line_set(line);
  TimingRecord *r = find_record(line);

  if (r != nullptr) {
    r->last_touch = demand_clock;
    if (r->flags & EVICTED) train_return(*r, set);
    if ((r->flags & OUTSTANDING) && !cache_hit && !(r->flags & LATE_SEEN))
      note_late(*r);
    if (useful_prefetch) {
      reward_useful(*r);
      r->flags &= static_cast<uint8_t>(~(PREFETCHED | OUTSTANDING | LATE_SEEN));
    } else if (cache_hit) {
      r->flags &= static_cast<uint8_t>(~(OUTSTANDING | LATE_SEEN));
    }
    if (cache_hit) r->flags |= RESIDENT;
  }

  int32_t stride = 0;
  const bool stride_ready = update_ip_stride(line, ip, stride);

  ReturnCandidate candidate;
  if (best_return_candidate(set, candidate)) {
    if (try_request(candidate.line, candidate.record)) return;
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
    if (old.flags & PREFETCHED) penalize_unused(old);
    old.last_evict_fill = set_fill_count[fill_set];
    old.last_touch = demand_clock;
    old.flags = static_cast<uint8_t>((old.flags | EVICTED) &
                                     ~(RESIDENT | OUTSTANDING | PREFETCHED | LATE_SEEN));
  }

  const uint64_t line = addr >> 6;
  TimingRecord &incoming = get_record(line);
  incoming.last_touch = demand_clock;
  incoming.flags |= RESIDENT;
  incoming.flags &= static_cast<uint8_t>(~(EVICTED | OUTSTANDING | PREFETCHED | LATE_SEEN));
  if (prefetch) incoming.flags |= PREFETCHED;
}