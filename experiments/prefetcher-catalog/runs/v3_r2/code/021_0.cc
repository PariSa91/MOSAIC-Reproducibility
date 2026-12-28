#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 8;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t IP_ENTRIES = 512;

struct LineRecord {
  uint64_t line;
  uint32_t last_evict_fill;
  uint32_t retry_until;
  uint16_t last_touch;
  uint16_t issue_fill;
  uint16_t interval;
  uint16_t pending_interval;
  uint16_t owner_sig;
  uint8_t confidence;
  uint8_t trust;
  uint8_t lead;
  uint8_t context_conf;
  uint8_t flags;
  uint8_t pending_count;
};

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  uint32_t retry_until;
  int32_t stride;
  uint32_t valid;
};

struct Candidate {
  LineRecord *record;
  uint64_t line;
  uint32_t remaining;
};

constexpr uint8_t VALID = 1;
constexpr uint8_t RESIDENT = 2;
constexpr uint8_t EVICTED = 4;
constexpr uint8_t OUTSTANDING = 8;
constexpr uint8_t PREFETCHED = 16;
constexpr uint8_t LATE_SEEN = 32;
constexpr uint8_t OWNER_VALID = 64;

LineRecord records[NUM_RECORDS];
uint32_t set_fill_count[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
uint32_t demand_clock;
uint32_t scan_cursor;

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

uint16_t owner_signature(uint64_t ip) {
  const uint64_t h = mix(ip);
  return static_cast<uint16_t>((h ^ (h >> 16) ^ (h >> 32) ^ (h >> 48)) & 0xffffU);
}

LineRecord *find_record(uint64_t line) {
  const uint32_t base = line_set(line) * RECORDS_PER_SET;
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    LineRecord &r = records[base + i];
    if ((r.flags & VALID) && r.line == line) return &r;
  }
  return nullptr;
}

int replacement_score(const LineRecord &r) {
  if (!(r.flags & VALID)) return -1;
  int score = static_cast<int>(r.confidence) * 8 +
              static_cast<int>(r.context_conf) * 10 +
              static_cast<int>(r.trust) * 3;
  if (r.flags & EVICTED) score += 12;
  if (r.flags & OUTSTANDING) score += 8;
  if (r.flags & RESIDENT) score += 2;
  return score;
}

LineRecord &get_record(uint64_t line) {
  const uint32_t base = line_set(line) * RECORDS_PER_SET;
  LineRecord *victim = &records[base];
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    LineRecord &r = records[base + i];
    if ((r.flags & VALID) && r.line == line) return r;
    if (!(r.flags & VALID)) {
      victim = &r;
      break;
    }
    const int candidate_score = replacement_score(r);
    const int victim_score = replacement_score(*victim);
    const uint16_t candidate_age = static_cast<uint16_t>(demand_clock - r.last_touch);
    const uint16_t victim_age = static_cast<uint16_t>(demand_clock - victim->last_touch);
    if (candidate_score < victim_score ||
        (candidate_score == victim_score && candidate_age > victim_age))
      victim = &r;
  }
  memset(victim, 0, sizeof(*victim));
  victim->line = line;
  victim->last_touch = static_cast<uint16_t>(demand_clock);
  victim->lead = 32;
  victim->flags = VALID;
  return *victim;
}

void reward_useful(LineRecord &r) {
  if (r.trust < 7) ++r.trust;
  if (r.lead > 10) --r.lead;
}

void penalize_unused(LineRecord &r) {
  r.trust = r.trust > 2 ? static_cast<uint8_t>(r.trust - 2) : 0;
  if (r.confidence > 0) --r.confidence;
  if (r.context_conf > 0) --r.context_conf;
  if (r.lead > 8) {
    const uint32_t next = static_cast<uint32_t>(r.lead) - 4;
    r.lead = static_cast<uint8_t>(next < 8 ? 8 : next);
  }
}

void note_late(LineRecord &r) {
  const uint16_t fills = static_cast<uint16_t>(
      set_fill_count[line_set(r.line)] - r.issue_fill);
  const uint32_t increment = std::max<uint32_t>(16, static_cast<uint32_t>(fills) + 12);
  r.lead = static_cast<uint8_t>(std::min<uint32_t>(96,
      static_cast<uint32_t>(r.lead) + increment));
  r.flags |= LATE_SEEN;
}

void train_return(LineRecord &r, uint32_t set, uint16_t current_owner) {
  const uint32_t observed = std::max<uint32_t>(1,
      std::min<uint32_t>(65535, set_fill_count[set] - r.last_evict_fill));

  if (r.interval == 0) {
    r.interval = static_cast<uint16_t>(observed);
    r.confidence = 1;
    r.pending_count = 0;
    if (r.trust < 1) r.trust = 1;
  } else {
    const uint32_t old = r.interval;
    const uint32_t diff = observed > old ? observed - old : old - observed;
    const uint32_t tolerance = std::max<uint32_t>(2, old / 3);
    if (diff <= tolerance) {
      if (r.confidence < 7) ++r.confidence;
      if (r.trust < 7) ++r.trust;
      r.interval = static_cast<uint16_t>((3 * old + observed + 2) / 4);
      r.pending_count = 0;
    } else {
      // Require a second nearby observation before treating a phase shift as
      // a new return cadence; then move promptly rather than retaining a stale EWMA.
      const uint32_t pending = r.pending_interval;
      const uint32_t pdiff = observed > pending ? observed - pending : pending - observed;
      const uint32_t ptol = std::max<uint32_t>(2, pending / 3);
      if (r.pending_count != 0 && pdiff <= ptol) {
        r.interval = static_cast<uint16_t>((old + observed + 1) / 2);
        r.confidence = 1;
        if (r.trust > 1) --r.trust;
        r.pending_count = 0;
      } else {
        r.pending_interval = static_cast<uint16_t>(observed);
        r.pending_count = 1;
        if (r.confidence > 0) --r.confidence;
        if (r.trust > 0) --r.trust;
        // A single large change still nudges the estimate toward the new sample.
        r.interval = static_cast<uint16_t>((old + 3 * observed + 2) / 4);
      }
    }
  }

  if (r.flags & OWNER_VALID) {
    if (r.owner_sig == current_owner) {
      if (r.context_conf < 7) ++r.context_conf;
    } else if (r.context_conf > 0) {
      --r.context_conf;
    }
  }
  r.flags &= static_cast<uint8_t>(~EVICTED);
}

bool candidate_is_present_or_pending(uint64_t line) {
  LineRecord *r = find_record(line);
  return r != nullptr && (r->flags & (RESIDENT | OUTSTANDING)) != 0;
}

bool best_return_candidate(uint32_t accessed_set, Candidate &best) {
  bool found = false;
  for (uint32_t pass = 0; pass < NUM_SETS; ++pass) {
    const uint32_t set = pass == 0 ? accessed_set :
        ((scan_cursor + pass - 1) & (NUM_SETS - 1));
    if (pass != 0 && set == accessed_set) continue;

    const uint32_t base = set * RECORDS_PER_SET;
    for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
      LineRecord &r = records[base + i];
      if (!(r.flags & VALID) || !(r.flags & EVICTED) ||
          (r.flags & (RESIDENT | OUTSTANDING)) ||
          !(r.flags & OWNER_VALID) || r.interval == 0 ||
          r.confidence < 2 || r.context_conf < 2 || r.trust < 1 ||
          !deadline_reached(demand_clock, r.retry_until))
        continue;

      const uint32_t elapsed = set_fill_count[set] - r.last_evict_fill;
      if (elapsed >= r.interval) continue;
      const uint32_t remaining = static_cast<uint32_t>(r.interval) - elapsed;
      const uint32_t adaptive_lead = std::max<uint32_t>(8, r.interval / 2);
      const uint32_t effective_lead = std::min<uint32_t>(r.lead, adaptive_lead);
      if (remaining > effective_lead) continue;

      if (!found || remaining < best.remaining ||
          (remaining == best.remaining && r.context_conf > best.record->context_conf)) {
        best.record = &r;
        best.line = r.line;
        best.remaining = remaining;
        found = true;
      }
    }
  }
  scan_cursor = (scan_cursor + 8) & (NUM_SETS - 1);
  return found;
}

bool update_ip_stride(uint64_t line, uint64_t ip, int32_t &predicted_stride,
                      IpEntry *&entry) {
  entry = &ip_table[static_cast<uint32_t>(mix(ip)) & (IP_ENTRIES - 1)];
  IpEntry &e = *entry;
  predicted_stride = 0;
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.valid = 1;
    e.retry_until = 0;
    return false;
  }

  const int64_t delta = static_cast<int64_t>(line) -
                        static_cast<int64_t>(e.last_line);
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

bool try_request(uint64_t line, LineRecord *record) {
  if (candidate_is_present_or_pending(line)) return false;
  if (prefetch_line(line << 6, 1) == 0) {
    if (record != nullptr) record->retry_until = demand_clock + 8;
    return false;
  }

  if (record == nullptr) record = &get_record(line);
  record->flags |= OUTSTANDING;
  record->flags &= static_cast<uint8_t>(~LATE_SEEN);
  record->issue_fill = static_cast<uint16_t>(set_fill_count[line_set(line)]);
  return true;
}

void issue_stride_fallback(uint64_t line, int32_t stride, IpEntry &entry) {
  if (!deadline_reached(demand_clock, entry.retry_until)) return;
  for (int d = 1; d <= 3; ++d) {
    const int64_t signed_candidate = static_cast<int64_t>(line) +
                                     static_cast<int64_t>(stride) * d;
    if (signed_candidate < 0) break;
    const uint64_t candidate = static_cast<uint64_t>(signed_candidate);
    if ((candidate >> 6) != (line >> 6)) break;
    if (candidate_is_present_or_pending(candidate)) continue;
    if (prefetch_line(candidate << 6, 1) == 0) {
      entry.retry_until = demand_clock + 8;
      break;
    }
    LineRecord &r = get_record(candidate);
    r.flags |= OUTSTANDING;
    r.flags &= static_cast<uint8_t>(~LATE_SEEN);
    r.issue_fill = static_cast<uint16_t>(set_fill_count[line_set(candidate)]);
  }
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(ip_table, 0, sizeof(ip_table));
  demand_clock = 0;
  scan_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++demand_clock;
  const uint64_t line = addr >> 6;
  const uint32_t set = line_set(line);
  const uint16_t owner = owner_signature(ip);
  LineRecord &r = get_record(line);

  r.last_touch = static_cast<uint16_t>(demand_clock);
  if (r.flags & EVICTED) train_return(r, set, owner);
  if ((r.flags & OUTSTANDING) && !cache_hit && !(r.flags & LATE_SEEN))
    note_late(r);
  if (useful_prefetch) {
    reward_useful(r);
    r.flags &= static_cast<uint8_t>(~(PREFETCHED | OUTSTANDING | LATE_SEEN));
  } else if (cache_hit) {
    r.flags &= static_cast<uint8_t>(~(OUTSTANDING | LATE_SEEN));
  }
  if (cache_hit) r.flags |= RESIDENT;

  r.owner_sig = owner;
  r.flags |= OWNER_VALID;

  int32_t stride = 0;
  IpEntry *ip_entry = nullptr;
  const bool stride_ready = update_ip_stride(line, ip, stride, ip_entry);

  Candidate candidate;
  if (best_return_candidate(set, candidate)) {
    // Do not immediately add stride traffic when the primary return request
    // was refused; the per-record retry deadline prevents repeated queue pressure.
    if (try_request(candidate.line, candidate.record)) return;
    return;
  }
  if (stride_ready && ip_entry != nullptr)
    issue_stride_fallback(line, stride, *ip_entry);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= static_cast<int>(NUM_SETS)) return;
  const uint32_t fill_set = static_cast<uint32_t>(set);
  ++set_fill_count[fill_set];

  if (evicted_addr != 0) {
    const uint64_t victim_line = evicted_addr >> 6;
    LineRecord &old = get_record(victim_line);
    if (old.flags & PREFETCHED) penalize_unused(old);
    old.last_evict_fill = set_fill_count[fill_set];
    old.last_touch = static_cast<uint16_t>(demand_clock);
    old.flags = static_cast<uint8_t>((old.flags | EVICTED) &
        ~(RESIDENT | OUTSTANDING | PREFETCHED | LATE_SEEN));
  }

  const uint64_t line = addr >> 6;
  LineRecord &incoming = get_record(line);
  incoming.last_touch = static_cast<uint16_t>(demand_clock);
  incoming.flags |= RESIDENT;
  incoming.flags &= static_cast<uint8_t>(~(EVICTED | OUTSTANDING | PREFETCHED | LATE_SEEN));
  if (prefetch) incoming.flags |= PREFETCHED;
}