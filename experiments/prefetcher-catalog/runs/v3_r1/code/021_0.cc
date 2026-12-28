#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 256;
constexpr uint32_t CAL_SIZE = 256;
constexpr uint32_t HISTORY_SIZE = 256;
constexpr uint32_t PHASE_BUCKETS = 8;
constexpr uint32_t MAX_INTERVAL = 65535;
constexpr int16_t NONE = -1;
constexpr uint8_t VALID = 1u;
constexpr uint8_t SCHEDULED = 2u;
constexpr uint8_t RESIDENT = 4u;
constexpr uint8_t PENDING = 8u;

#pragma pack(push, 1)
struct PhaseModel {
  uint16_t interval;
  uint8_t score;
  uint8_t return_phase;
  uint8_t reserved;
};
struct RecEntry {
  uint64_t line;
  uint32_t last;
  uint32_t due;
  uint32_t target;
  int16_t next;
  uint8_t last_bucket;
  uint8_t lead;
  uint8_t good_streak;
  uint8_t retry;
  uint8_t flags;
  PhaseModel model[PHASE_BUCKETS];
};
#pragma pack(pop)

RecEntry rec_table[REC_SIZE];
int16_t calendar[CAL_SIZE];
uint8_t set_history[HISTORY_SIZE];
uint32_t history_count;
uint16_t rotation_period;
uint8_t rotation_confidence;
uint8_t active_period;

uint32_t mix32(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}

uint32_t rec_index(uint64_t line) {
  return mix32(line) & (REC_SIZE - 1);
}

void unlink_schedule(uint32_t index) {
  RecEntry &e = rec_table[index];
  if (!(e.flags & SCHEDULED)) return;
  int16_t *link = &calendar[e.due & (CAL_SIZE - 1)];
  while (*link != NONE) {
    if (*link == static_cast<int16_t>(index)) {
      *link = rec_table[*link].next;
      break;
    }
    link = &rec_table[*link].next;
  }
  e.next = NONE;
  e.flags &= static_cast<uint8_t>(~SCHEDULED);
}

void schedule_at(uint32_t index, uint32_t when) {
  RecEntry &e = rec_table[index];
  unlink_schedule(index);
  e.due = when;
  const uint32_t bucket = when & (CAL_SIZE - 1);
  e.next = calendar[bucket];
  calendar[bucket] = static_cast<int16_t>(index);
  e.flags |= SCHEDULED;
}

uint32_t get_rec_entry(uint64_t line) {
  const uint32_t index = rec_index(line);
  RecEntry &e = rec_table[index];
  if (!(e.flags & VALID) || e.line != line) {
    unlink_schedule(index);
    memset(&e, 0, sizeof(e));
    e.line = line;
    e.next = NONE;
    e.lead = 3;
    e.flags = VALID;
  }
  return index;
}

uint8_t effective_period() {
  return (rotation_period != 0 && rotation_confidence >= 3)
      ? static_cast<uint8_t>(rotation_period) : 1;
}

void clear_phase_models() {
  for (uint32_t i = 0; i < REC_SIZE; ++i) {
    RecEntry &e = rec_table[i];
    if (!(e.flags & VALID)) continue;
    unlink_schedule(i);
    memset(e.model, 0, sizeof(e.model));
    e.last = 0;
    e.last_bucket = 0;
    e.retry = 0;
  }
}

void update_rotation(uint8_t set) {
  set_history[history_count & (HISTORY_SIZE - 1)] = set;
  ++history_count;

  // Period detection is amortized, while the history itself is updated on
  // every demand so the phase remains aligned to the actual access stream.
  if ((history_count & 31u) != 0) return;

  uint16_t best_period = 0;
  for (uint32_t p = 1; p <= 32; ++p) {
    if (history_count < 4 * p) continue;
    uint32_t mismatches = 0;
    for (uint32_t i = 0; i < p; ++i) {
      const uint8_t newest = set_history[(history_count - 1 - i) & (HISTORY_SIZE - 1)];
      for (uint32_t repeat = 1; repeat <= 3; ++repeat) {
        const uint8_t older = set_history[(history_count - 1 - i - repeat * p) & (HISTORY_SIZE - 1)];
        if (older != newest) ++mismatches;
      }
    }
    const uint32_t allowed = (p < 8) ? 0 : std::max<uint32_t>(1, p / 8);
    if (mismatches <= allowed) {
      best_period = static_cast<uint16_t>(p);
      break;
    }
  }

  if (best_period == 0) {
    rotation_period = 0;
    rotation_confidence = 0;
  } else if (best_period == rotation_period) {
    if (rotation_confidence < 7) ++rotation_confidence;
  } else {
    rotation_period = best_period;
    rotation_confidence = 1;
  }

  const uint8_t new_period = effective_period();
  if (new_period != active_period) {
    active_period = new_period;
    clear_phase_models();
  }
}

uint32_t current_cycle_phase() {
  const uint32_t p = effective_period();
  return (history_count - 1) % p;
}

uint8_t phase_bucket(uint32_t phase, uint32_t period) {
  uint32_t bucket = (phase * PHASE_BUCKETS) / period;
  if (bucket >= PHASE_BUCKETS) bucket = PHASE_BUCKETS - 1;
  return static_cast<uint8_t>(bucket);
}

void update_phase_model(PhaseModel &m, uint32_t sample, uint8_t return_phase) {
  sample = std::min<uint32_t>(sample, MAX_INTERVAL);
  if (m.interval == 0) {
    m.interval = static_cast<uint16_t>(sample);
    m.score = 1;
    m.return_phase = return_phase;
    return;
  }

  const uint32_t old = m.interval;
  const uint32_t error = sample > old ? sample - old : old - sample;
  const uint32_t tolerance = std::max<uint32_t>(2, old / 8);
  if (error <= tolerance) {
    m.interval = static_cast<uint16_t>((3 * old + sample + 2) / 4);
    if (m.score < 7) ++m.score;
  } else {
    m.interval = static_cast<uint16_t>((old + sample + 1) / 2);
    if (m.score > 0) --m.score;
  }
  m.return_phase = return_phase;
}

void learn_line_return(RecEntry &e, uint32_t now, uint8_t source_bucket,
                       uint8_t return_phase) {
  if (e.last != 0 && now > e.last) {
    const uint32_t delta = now - e.last;
    update_phase_model(e.model[e.last_bucket], delta, return_phase);
  }
  e.last = now;
  e.last_bucket = source_bucket;
}

uint32_t aligned_target(uint32_t now, uint16_t interval,
                        uint8_t return_phase, uint32_t period) {
  uint32_t target = now + interval;
  const uint32_t predicted_phase = (target - 1) % period;
  const uint32_t forward = (static_cast<uint32_t>(return_phase) + period - predicted_phase) % period;
  int32_t adjustment = static_cast<int32_t>(forward);
  if (forward > period / 2) adjustment -= static_cast<int32_t>(period);
  if (adjustment < 0 && target <= static_cast<uint32_t>(-adjustment)) return 0;
  target = static_cast<uint32_t>(target + adjustment);
  return target;
}

void schedule_prediction(uint32_t index, uint32_t now, uint8_t bucket,
                         uint32_t period) {
  RecEntry &e = rec_table[index];
  PhaseModel &m = e.model[bucket];
  if (m.score < 3 || m.interval < 3 || (e.flags & (RESIDENT | PENDING))) return;

  const uint32_t target = aligned_target(now, m.interval, m.return_phase, period);
  if (target <= now + 1) return;
  const uint32_t lead = std::min<uint32_t>(e.lead, target - now - 1);
  const uint32_t issue_at = target - lead;
  if (issue_at <= now) return;

  e.target = target;
  e.retry = 0;
  schedule_at(index, issue_at);
}

void process_calendar(uint32_t now) {
  const uint32_t bucket = now & (CAL_SIZE - 1);
  int16_t current = calendar[bucket];
  int accepted_this_call = 0;

  while (current != NONE) {
    const uint32_t index = static_cast<uint32_t>(current);
    RecEntry &e = rec_table[index];
    const int16_t next = e.next;
    if (!(e.flags & SCHEDULED) || e.due != now) {
      current = next;
      continue;
    }
    unlink_schedule(index);

    const uint32_t remaining = e.target - now;
    const bool before_target = remaining != 0 && remaining < 0x80000000u;
    const bool eligible = before_target && !(e.flags & (RESIDENT | PENDING));
    bool accepted = false;
    if (eligible && accepted_this_call < 2) {
      if (prefetch_line(e.line << 6, 1) != 0) {
        e.flags |= PENDING;
        ++accepted_this_call;
        accepted = true;
      }
    }

    if (eligible && !accepted && e.retry < 3 && remaining > 1) {
      ++e.retry;
      schedule_at(index, now + 1);
    }
    current = next;
  }
}

void adapt_lead(RecEntry &e, int cache_hit, int useful_prefetch) {
  if ((e.flags & PENDING) && !cache_hit) {
    e.lead = static_cast<uint8_t>(std::min<uint32_t>(24, e.lead + 3));
    e.good_streak = 0;
  }
  if (useful_prefetch) {
    if (e.good_streak < 7) ++e.good_streak;
    if (e.good_streak >= 2 && e.lead > 1) {
      --e.lead;
      e.good_streak = 0;
    }
  }
  e.flags &= static_cast<uint8_t>(~PENDING);
  if (cache_hit || useful_prefetch) e.flags |= RESIDENT;
  else e.flags &= static_cast<uint8_t>(~RESIDENT);
}
} // namespace

void pf_init() {
  memset(rec_table, 0, sizeof(rec_table));
  memset(set_history, 0, sizeof(set_history));
  for (uint32_t i = 0; i < CAL_SIZE; ++i) calendar[i] = NONE;
  history_count = 0;
  rotation_period = 0;
  rotation_confidence = 0;
  active_period = 1;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  const uint64_t line = addr >> 6;
  update_rotation(static_cast<uint8_t>(line & 63u));

  const uint32_t now = history_count;
  const uint32_t period = effective_period();
  const uint32_t phase = current_cycle_phase();
  const uint8_t bucket = phase_bucket(phase, period);

  const uint32_t index = get_rec_entry(line);
  RecEntry &e = rec_table[index];
  unlink_schedule(index);
  adapt_lead(e, cache_hit, useful_prefetch);
  learn_line_return(e, now, bucket, static_cast<uint8_t>(phase));
  schedule_prediction(index, now, bucket, period);
  process_calendar(now);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const uint32_t index = rec_index(line);
  if ((rec_table[index].flags & VALID) && rec_table[index].line == line) {
    RecEntry &e = rec_table[index];
    e.flags |= RESIDENT;
    e.flags &= static_cast<uint8_t>(~PENDING);
    (void)prefetch;
  }

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const uint32_t evicted_index = rec_index(evicted_line);
    if ((rec_table[evicted_index].flags & VALID) &&
        rec_table[evicted_index].line == evicted_line) {
      RecEntry &e = rec_table[evicted_index];
      e.flags &= static_cast<uint8_t>(~(RESIDENT | PENDING));
    }
  }
}