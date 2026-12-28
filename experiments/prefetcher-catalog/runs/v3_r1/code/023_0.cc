#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 512;
constexpr uint32_t IP_SIZE = 256;
constexpr uint32_t HIST_SIZE = 128;
constexpr uint32_t CAL_SIZE = 256;
constexpr uint32_t PHASE_BUCKETS = 4;
constexpr uint8_t VALID = 1u;
constexpr uint8_t SCHEDULED = 2u;
constexpr uint8_t RESIDENT = 4u;
constexpr uint8_t PENDING = 8u;
constexpr int16_t NONE = -1;

struct Model {
  uint32_t interval;
  uint8_t confidence;
  uint8_t pad[3];
};
struct RecEntry {
  uint64_t line;
  uint32_t last;
  uint32_t due;
  uint32_t target;
  int16_t next;
  uint8_t last_bucket;
  uint8_t lead;
  uint8_t flags;
  uint8_t retry;
  Model aggregate;
  Model phase[PHASE_BUCKETS];
};
struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t last_stride;
  uint8_t confidence;
  uint8_t valid;
};

RecEntry rec[REC_SIZE];
IpEntry ip_table[IP_SIZE];
int16_t calendar[CAL_SIZE];
uint8_t set_history[HIST_SIZE];
uint32_t tick;
uint32_t history_count;
uint16_t active_period;
uint16_t candidate_period;
uint8_t candidate_streak;

uint32_t mix32(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}
uint32_t rec_index(uint64_t line) { return mix32(line) & (REC_SIZE - 1); }

void unlink_schedule(uint32_t index) {
  RecEntry &e = rec[index];
  if (!(e.flags & SCHEDULED)) return;
  int16_t *link = &calendar[e.due & (CAL_SIZE - 1)];
  while (*link != NONE) {
    if (*link == static_cast<int16_t>(index)) {
      *link = rec[*link].next;
      break;
    }
    link = &rec[*link].next;
  }
  e.next = NONE;
  e.flags &= static_cast<uint8_t>(~SCHEDULED);
}

void schedule_at(uint32_t index, uint32_t when) {
  RecEntry &e = rec[index];
  unlink_schedule(index);
  e.due = when;
  const uint32_t bucket = when & (CAL_SIZE - 1);
  e.next = calendar[bucket];
  calendar[bucket] = static_cast<int16_t>(index);
  e.flags |= SCHEDULED;
}

uint32_t get_entry(uint64_t line) {
  const uint32_t index = rec_index(line);
  RecEntry &e = rec[index];
  if (!(e.flags & VALID) || e.line != line) {
    unlink_schedule(index);
    memset(&e, 0, sizeof(e));
    e.line = line;
    e.next = NONE;
    e.lead = 16;
    e.flags = VALID;
  }
  return index;
}

void detect_set_period(uint8_t set) {
  set_history[history_count & (HIST_SIZE - 1)] = set;
  ++history_count;
  if ((history_count & 63u) != 0 || history_count < 64) return;

  uint16_t found = 0;
  for (uint32_t p = 1; p <= 16; ++p) {
    if (history_count < 4 * p) continue;
    bool match = true;
    for (uint32_t i = 0; i < p && match; ++i) {
      const uint8_t newest = set_history[(history_count - 1 - i) & (HIST_SIZE - 1)];
      for (uint32_t repeat = 1; repeat <= 3; ++repeat) {
        if (set_history[(history_count - 1 - i - repeat * p) & (HIST_SIZE - 1)] != newest) {
          match = false;
          break;
        }
      }
    }
    if (match) {
      found = static_cast<uint16_t>(p);
      break;
    }
  }

  if (found == 0) {
    candidate_period = 0;
    candidate_streak = 0;
    active_period = 0;
    return;
  }
  if (found == candidate_period) {
    if (candidate_streak < 7) ++candidate_streak;
  } else {
    candidate_period = found;
    candidate_streak = 1;
  }
  // Require repeated, exact evidence before phase-conditioned estimates are used.
  active_period = candidate_streak >= 2 ? candidate_period : 0;
}

uint8_t phase_bucket(uint32_t now, uint32_t period) {
  if (period == 0) return 0;
  const uint32_t phase = (now - 1) % period;
  uint32_t b = (phase * PHASE_BUCKETS) / period;
  if (b >= PHASE_BUCKETS) b = PHASE_BUCKETS - 1;
  return static_cast<uint8_t>(b);
}

void update_model(Model &m, uint32_t sample) {
  if (sample == 0) return;
  if (m.interval == 0) {
    m.interval = sample;
    m.confidence = 1;
    return;
  }
  const uint32_t old = m.interval;
  const uint32_t err = sample > old ? sample - old : old - sample;
  const uint32_t tolerance = std::max<uint32_t>(3, old / 4);
  if (err <= tolerance) {
    m.interval = (3 * old + sample + 2) / 4;
    if (m.confidence < 7) ++m.confidence;
  } else {
    // Move promptly when a line's reuse interval changes, but lower trust until
    // subsequent returns support the new estimate.
    m.interval = (old + sample + 1) / 2;
    if (m.confidence > 0) --m.confidence;
  }
}

bool choose_interval(const RecEntry &e, uint8_t bucket, uint32_t &interval) {
  if (active_period != 0 && e.phase[bucket].confidence >= 3) {
    interval = e.phase[bucket].interval;
    return interval >= 2;
  }
  if (e.aggregate.confidence >= 3) {
    interval = e.aggregate.interval;
    return interval >= 2;
  }
  return false;
}

void schedule_return(uint32_t index, uint32_t now, uint8_t bucket) {
  RecEntry &e = rec[index];
  uint32_t interval = 0;
  if (!choose_interval(e, bucket, interval)) return;
  // Lead is in demand accesses, since no cycle counter is provided by the API.
  const uint32_t lead = std::min<uint32_t>(e.lead, interval > 1 ? interval - 1 : 1);
  const uint32_t until_issue = interval > lead ? interval - lead : 1;
  e.target = now + interval;
  e.retry = 0;
  schedule_at(index, now + until_issue);
}

bool process_calendar(uint32_t now) {
  const uint32_t b = now & (CAL_SIZE - 1);
  int16_t current = calendar[b];
  bool attempted = false;
  while (current != NONE) {
    const uint32_t index = static_cast<uint32_t>(current);
    RecEntry &e = rec[index];
    const int16_t next = e.next;
    if (!(e.flags & SCHEDULED) || e.due != now) {
      current = next;
      continue;
    }
    unlink_schedule(index);
    const uint32_t remaining = e.target - now;
    const bool target_ahead = remaining != 0 && remaining < 0x80000000u;
    if (target_ahead && !(e.flags & (RESIDENT | PENDING)) && !attempted) {
      attempted = true;
      if (prefetch_line(e.line << 6, 1) != 0) {
        e.flags |= PENDING;
      } else if (e.retry < 3 && remaining > 1) {
        ++e.retry;
        schedule_at(index, now + 1);
      }
    }
    current = next;
  }
  return attempted;
}

void update_ip_stride(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[mix32(ip) & (IP_SIZE - 1)];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.last_stride = 0;
    e.confidence = 0;
    e.valid = 1;
    return;
  }
  const int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (stride != 0 && stride == e.last_stride) {
    if (e.confidence < 3) ++e.confidence;
    if (e.confidence >= 2) {
      const int64_t target = static_cast<int64_t>(line) + stride;
      if (target >= 0 && (static_cast<uint64_t>(target) >> 6) == (line >> 6))
        prefetch_line(static_cast<uint64_t>(target) << 6, 1);
    }
  } else {
    e.confidence = 0;
  }
  e.last_stride = stride;
  e.last_line = line;
}
} // namespace

void pf_init() {
  memset(rec, 0, sizeof(rec));
  memset(ip_table, 0, sizeof(ip_table));
  memset(set_history, 0, sizeof(set_history));
  for (uint32_t i = 0; i < CAL_SIZE; ++i) calendar[i] = NONE;
  tick = 0;
  history_count = 0;
  active_period = 0;
  candidate_period = 0;
  candidate_streak = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  detect_set_period(static_cast<uint8_t>(line & 63u));
  const uint32_t now = ++tick;
  const bool calendar_attempted = process_calendar(now);
  const uint32_t index = get_entry(line);
  RecEntry &e = rec[index];

  if ((e.flags & PENDING) && !cache_hit) {
    // The demand beat an outstanding prefetch: raise lead quickly, without
    // issuing duplicates while that request is still in flight.
    e.lead = static_cast<uint8_t>(std::min<uint32_t>(48, e.lead + 4));
  }
  if (useful_prefetch) {
    if (e.lead > 2) --e.lead;
    e.flags &= static_cast<uint8_t>(~PENDING);
  }
  if (cache_hit) e.flags |= RESIDENT;
  else e.flags &= static_cast<uint8_t>(~RESIDENT);
  unlink_schedule(index);

  const uint8_t bucket = phase_bucket(now, active_period);
  if (e.last != 0 && now > e.last) {
    const uint32_t delta = now - e.last;
    update_model(e.aggregate, delta);
    update_model(e.phase[e.last_bucket], delta);
  }
  e.last = now;
  e.last_bucket = bucket;

  uint32_t predicted = 0;
  const bool has_recurrence = choose_interval(e, bucket, predicted);
  schedule_return(index, now, bucket);

  // Stride is deliberately only a backstop for instructions with no trusted
  // same-line recurrence estimate; it cannot displace the phase-return rule.
  if (!has_recurrence && !calendar_attempted)
    update_ip_stride(line, ip);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;
  const uint64_t line = addr >> 6;
  const uint32_t index = rec_index(line);
  if ((rec[index].flags & VALID) && rec[index].line == line) {
    rec[index].flags |= RESIDENT;
    rec[index].flags &= static_cast<uint8_t>(~PENDING);
  }
  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const uint32_t old_index = rec_index(old_line);
    if ((rec[old_index].flags & VALID) && rec[old_index].line == old_line)
      rec[old_index].flags &= static_cast<uint8_t>(~RESIDENT);
  }
}