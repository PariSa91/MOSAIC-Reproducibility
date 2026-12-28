#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 16;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t IP_ENTRIES = 256;
constexpr uint32_t CALENDAR_SIZE = 4;
constexpr uint32_t SHADOW_SIZE = 4;
constexpr uint32_t CALENDAR_HORIZON = 32;

// flags: valid, resident, evicted-and-awaiting-return, request outstanding,
// prefetched fill resident and not yet known useful.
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
  uint32_t valid;
};

struct Deadline {
  uint64_t line;
  uint32_t fill_tick;
  uint32_t valid;
};

// A shadow links a line displaced by a prefetch fill to the prefetch line.
// A demand return of the victim before that prefetch is useful is evidence
// that the fill caused a harmful set collision.
struct VictimShadow {
  uint64_t victim_line;
  uint64_t incoming_line;
  uint32_t fill_tick;
  uint8_t valid;
  uint8_t incoming_used;
  uint16_t padding;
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
uint8_t collision_penalty[NUM_SETS];
Deadline calendar[NUM_SETS][CALENDAR_SIZE];
VictimShadow shadows[NUM_SETS][SHADOW_SIZE];
uint32_t shadow_cursor[NUM_SETS];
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

void note_late(uint32_t set) {
  if (set_lead[set] < 24) {
    const uint32_t next = static_cast<uint32_t>(set_lead[set]) + 2;
    set_lead[set] = static_cast<uint8_t>(next > 24 ? 24 : next);
  }
}

void note_useful(uint32_t set) {
  if (set_lead[set] > 2) --set_lead[set];
  if (collision_penalty[set] > 0) --collision_penalty[set];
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

void refresh_calendar(uint32_t set) {
  for (uint32_t i = 0; i < CALENDAR_SIZE; ++i) {
    calendar[set][i].valid = 0;
    calendar[set][i].line = 0;
    calendar[set][i].fill_tick = 0;
  }

  uint32_t best_delta[CALENDAR_SIZE] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
  const uint32_t base = set * RECORDS_PER_SET;
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    TimingRecord &r = records[base + i];
    if (!(r.flags & 1) || !(r.flags & 4) || (r.flags & 2) ||
        r.interval == 0 || r.confidence < 2)
      continue;
    const uint32_t elapsed = set_fill_count[set] - r.last_evict_fill;
    if (elapsed >= r.interval) continue;
    const uint32_t remaining = static_cast<uint32_t>(r.interval) - elapsed;
    if (remaining > CALENDAR_HORIZON) continue;

    uint32_t slot = CALENDAR_SIZE;
    for (uint32_t j = 0; j < CALENDAR_SIZE; ++j) {
      if (remaining < best_delta[j]) { slot = j; break; }
    }
    if (slot == CALENDAR_SIZE) continue;
    for (uint32_t j = CALENDAR_SIZE - 1; j > slot; --j) {
      best_delta[j] = best_delta[j - 1];
      calendar[set][j] = calendar[set][j - 1];
    }
    best_delta[slot] = remaining;
    calendar[set][slot].line = r.tag_plus_one - 1;
    calendar[set][slot].fill_tick = r.last_evict_fill + r.interval;
    calendar[set][slot].valid = 1;
  }
}

// The calendar lists predicted demand deadlines for lines competing in the
// destination set. A candidate is rejected when its expected residence-to-use
// window overlaps one of those deadlines, except when it is that returning line.
bool shield_allows(uint64_t candidate_line, uint32_t destination_set,
                   uint32_t fill_to_demand_window) {
  refresh_calendar(destination_set);
  uint32_t risk_window = fill_to_demand_window;
  risk_window += static_cast<uint32_t>(collision_penalty[destination_set]) * 2;
  if (risk_window > CALENDAR_HORIZON) risk_window = CALENDAR_HORIZON;

  for (uint32_t i = 0; i < CALENDAR_SIZE; ++i) {
    const Deadline &d = calendar[destination_set][i];
    if (!d.valid || d.line == candidate_line) continue;
    const uint32_t remaining = d.fill_tick - set_fill_count[destination_set];
    if (remaining <= risk_window) return false;
  }
  return true;
}

bool candidate_is_present_or_pending(uint64_t line) {
  TimingRecord *r = find_record(line);
  return r != nullptr && (r->flags & (2 | 8)) != 0;
}

bool try_request(uint64_t line, TimingRecord *record) {
  if (candidate_is_present_or_pending(line)) return false;
  if (prefetch_line(line << 6, 1) == 0) return false;
  if (record != nullptr) {
    record->flags |= 8;
    record->flags &= static_cast<uint8_t>(~4);
  } else {
    get_record(line).flags |= 8;
  }
  return true;
}

bool best_return_candidate(uint32_t accessed_set, ReturnCandidate &best) {
  bool found = false;
  const uint32_t lead_base = set_lead[accessed_set];
  for (uint32_t pass = 0; pass < 5; ++pass) {
    const uint32_t set = (pass == 0) ? accessed_set : (scan_cursor++ & (NUM_SETS - 1));
    if (pass != 0 && set == accessed_set) continue;
    const uint32_t base = set * RECORDS_PER_SET;
    for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
      TimingRecord &r = records[base + i];
      if (!(r.flags & 1) || !(r.flags & 4) || (r.flags & (2 | 8)) ||
          r.interval == 0 || r.confidence < 2)
        continue;
      const uint64_t line = r.tag_plus_one - 1;
      const uint32_t line_set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
      const uint32_t elapsed = set_fill_count[line_set] - r.last_evict_fill;
      if (elapsed >= r.interval) continue;
      const uint32_t remaining = static_cast<uint32_t>(r.interval) - elapsed;
      const uint32_t lead = (line_set == accessed_set) ? lead_base : set_lead[line_set];
      if (remaining > lead) continue;
      if (!shield_allows(line, line_set, remaining)) continue;
      if (!found || remaining < best.remaining) {
        best.record = &r;
        best.line = line;
        best.remaining = remaining;
        best.set = line_set;
        found = true;
      }
    }
  }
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

void issue_stride_fallback(uint64_t line, int32_t stride) {
  for (int d = 1; d <= 3; ++d) {
    const int64_t signed_candidate = static_cast<int64_t>(line) +
                                     static_cast<int64_t>(stride) * d;
    if (signed_candidate < 0) break;
    const uint64_t candidate = static_cast<uint64_t>(signed_candidate);
    if ((candidate >> 6) != (line >> 6)) break;
    const uint32_t set = static_cast<uint32_t>(candidate) & (NUM_SETS - 1);
    // Stride has no learned return interval; use a deliberately short,
    // conservative demand window and let the calendar decide if it is safe.
    if (!candidate_is_present_or_pending(candidate) &&
        shield_allows(candidate, set, 8)) {
      (void)try_request(candidate, nullptr);
      return;
    }
  }
}

void mark_prefetch_used(uint64_t line, uint32_t set) {
  for (uint32_t i = 0; i < SHADOW_SIZE; ++i) {
    VictimShadow &s = shadows[set][i];
    if (s.valid && s.incoming_line == line) s.incoming_used = 1;
  }
}

void note_victim_return(uint64_t line, uint32_t set) {
  for (uint32_t i = 0; i < SHADOW_SIZE; ++i) {
    VictimShadow &s = shadows[set][i];
    if (!s.valid || s.victim_line != line) continue;
    if (!s.incoming_used && collision_penalty[set] < 15)
      ++collision_penalty[set];
    s.valid = 0;
  }
}

void remember_prefetch_victim(uint32_t set, uint64_t victim_line,
                              uint64_t incoming_line) {
  uint32_t slot = shadow_cursor[set]++ & (SHADOW_SIZE - 1);
  shadows[set][slot].victim_line = victim_line;
  shadows[set][slot].incoming_line = incoming_line;
  shadows[set][slot].fill_tick = set_fill_count[set];
  shadows[set][slot].valid = 1;
  shadows[set][slot].incoming_used = 0;
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(collision_penalty, 0, sizeof(collision_penalty));
  memset(calendar, 0, sizeof(calendar));
  memset(shadows, 0, sizeof(shadows));
  memset(shadow_cursor, 0, sizeof(shadow_cursor));
  memset(ip_table, 0, sizeof(ip_table));
  for (uint32_t i = 0; i < NUM_SETS; ++i) set_lead[i] = 4;
  scan_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  TimingRecord *r = find_record(line);

  if (r != nullptr) {
    if (r->flags & 4) train_return(*r, set);
    if ((r->flags & 8) && !cache_hit) note_late(set);
    if (useful_prefetch) {
      note_useful(set);
      mark_prefetch_used(line, set);
      r->flags &= static_cast<uint8_t>(~16);
      r->flags &= static_cast<uint8_t>(~8);
    }
    if (cache_hit) r->flags |= 2;
  }
  note_victim_return(line, set);

  int32_t stride = 0;
  const bool stride_ready = update_ip_stride(line, ip, stride);

  ReturnCandidate candidate;
  if (best_return_candidate(set, candidate)) {
    if (try_request(candidate.line, candidate.record)) return;
  }

  // Stride is retained as a fallback candidate source only. The return
  // calendar and collision shadow make the decision whenever a return
  // candidate is available, and also screen every fallback destination.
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
    old.last_evict_fill = set_fill_count[fill_set];
    old.flags = static_cast<uint8_t>((old.flags | 4) & ~(2 | 8 | 16));
    if (prefetch) remember_prefetch_victim(fill_set, victim_line, addr >> 6);
  }

  const uint64_t line = addr >> 6;
  TimingRecord &incoming = get_record(line);
  incoming.flags |= 2;
  incoming.flags &= static_cast<uint8_t>(~(4 | 8 | 16));
  if (prefetch) incoming.flags |= 16;
}