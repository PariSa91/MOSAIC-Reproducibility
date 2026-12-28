#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 1024;
constexpr uint32_t CAL_SIZE = 256;
constexpr uint32_t STRIDE_SIZE = 128;
constexpr uint32_t HISTORY_SIZE = 256;
constexpr uint32_t MAX_INTERVAL = 65535;
constexpr int16_t NONE = -1;
constexpr uint8_t VALID = 1u;
constexpr uint8_t SCHEDULED = 2u;
constexpr uint8_t RESIDENT = 4u;
constexpr uint8_t PENDING = 8u;

#pragma pack(push, 1)
struct RecEntry {
  uint64_t line;
  uint32_t last;
  uint32_t due;
  uint16_t interval;
  int16_t next;
  uint8_t confidence;
  uint8_t deviation;
  uint8_t lead;
  uint8_t flags;
};
struct StrideEntry {
  uint32_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};
#pragma pack(pop)

RecEntry rec_table[REC_SIZE];
int16_t calendar[CAL_SIZE];
StrideEntry stride_table[STRIDE_SIZE];
uint8_t set_history[HISTORY_SIZE];
uint32_t history_count;
uint32_t demand_ordinal;
uint16_t rotation_period;
uint8_t rotation_confidence;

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
    e.flags = VALID;
  }
  return index;
}

uint32_t history_back(uint32_t back) {
  return set_history[(history_count - 1 - back) & (HISTORY_SIZE - 1)];
}

void detect_rotation() {
  uint16_t best_period = 0;
  const uint32_t max_period = 64;
  for (uint32_t p = 1; p <= max_period; ++p) {
    if (history_count < 4 * p) continue;
    uint32_t mismatches = 0;
    for (uint32_t i = 0; i < p; ++i) {
      const uint32_t newest = history_back(i);
      if (history_back(i + p) != newest) ++mismatches;
      if (history_back(i + 2 * p) != newest) ++mismatches;
      if (history_back(i + 3 * p) != newest) ++mismatches;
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
}

void update_rotation(uint8_t set) {
  set_history[history_count & (HISTORY_SIZE - 1)] = set;
  ++history_count;
  // The sequence changes by one sample per demand; avoid repeating the full
  // periodicity search on every load while still adapting frequently.
  if ((history_count & 15u) == 0) detect_rotation();
}

bool rotation_ready() {
  return rotation_period != 0 && rotation_confidence >= 3;
}

uint8_t predicted_set(uint32_t offset) {
  const uint32_t p = rotation_period;
  const uint32_t start = history_count - p;
  return set_history[(start + ((offset - 1) % p)) & (HISTORY_SIZE - 1)];
}

uint32_t recurrence_lead(const RecEntry &e) {
  if (e.interval <= 1) return 0;
  uint32_t lead = e.lead;
  if (lead == 0) lead = std::max<uint32_t>(3, e.interval / 4);
  lead = std::min<uint32_t>(64, lead);
  return std::min<uint32_t>(lead, static_cast<uint32_t>(e.interval) - 1);
}

uint32_t choose_issue_delay(const RecEntry &e) {
  const uint32_t base = std::max<uint32_t>(1,
      static_cast<uint32_t>(e.interval) - recurrence_lead(e));
  if (!rotation_ready()) return base;

  // Use the target set's predicted sequence position to time the request,
  // rather than vetoing a reuse candidate when the set pattern disagrees.
  const uint32_t horizon = e.interval;
  uint32_t latest_visit = 0;
  const uint32_t search = std::min<uint32_t>(horizon, 2 * rotation_period);
  for (uint32_t off = 1; off <= search; ++off) {
    if (predicted_set(off) == static_cast<uint8_t>(e.line & 63u))
      latest_visit = off;
  }
  if (latest_visit == 0 || latest_visit < base) return base;
  const uint32_t adjusted = latest_visit > recurrence_lead(e)
      ? latest_visit - recurrence_lead(e) : 1;
  return std::max<uint32_t>(base, adjusted);
}

void update_interval(RecEntry &e, uint32_t sample) {
  if (e.interval == 0) {
    e.interval = static_cast<uint16_t>(sample);
    e.confidence = 1;
    e.deviation = 0;
    return;
  }
  const uint32_t estimate = e.interval;
  const uint32_t error = sample > estimate ? sample - estimate : estimate - sample;
  const uint32_t tolerance = std::max<uint32_t>(2,
      std::max<uint32_t>(estimate / 10, 2u * e.deviation + 1u));
  if (error <= tolerance) {
    e.interval = static_cast<uint16_t>((3 * estimate + sample + 2) / 4);
    e.deviation = static_cast<uint8_t>(std::min<uint32_t>(255,
        (3u * e.deviation + error + 2) / 4));
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.interval = static_cast<uint16_t>(sample);
    e.deviation = static_cast<uint8_t>(std::min<uint32_t>(255, error));
    e.confidence = 1;
  }
}

void learn_recurrence(uint32_t index, uint32_t now, int cache_hit,
                      int useful_prefetch) {
  RecEntry &e = rec_table[index];
  const bool was_pending = (e.flags & PENDING) != 0;
  unlink_schedule(index);

  // A demand that arrives while its request is outstanding is direct evidence
  // that the learned lead was too short. Timely use cautiously reduces it.
  if (!cache_hit && was_pending) {
    const uint32_t old_lead = recurrence_lead(e);
    e.lead = static_cast<uint8_t>(std::min<uint32_t>(96,
        old_lead + std::max<uint32_t>(3, old_lead / 2)));
  } else if (useful_prefetch && e.lead > 3) {
    --e.lead;
  }

  if (useful_prefetch && e.confidence < 7) ++e.confidence;
  if (cache_hit || useful_prefetch) e.flags |= RESIDENT;
  else e.flags &= static_cast<uint8_t>(~RESIDENT);
  if (cache_hit || useful_prefetch) e.flags &= static_cast<uint8_t>(~PENDING);

  const uint32_t delta = now - e.last;
  if (e.last != 0 && delta != 0 && delta < 0x80000000u)
    update_interval(e, std::min<uint32_t>(delta, MAX_INTERVAL));
  e.last = now;
  if (e.interval != 0) schedule_at(index, now + choose_issue_delay(e));
}

bool process_calendar(uint32_t now, int &accepted_this_call) {
  const uint32_t bucket = now & (CAL_SIZE - 1);
  int16_t current = calendar[bucket];
  bool issued = false;
  while (current != NONE) {
    const uint32_t index = static_cast<uint32_t>(current);
    RecEntry &e = rec_table[index];
    const int16_t next = e.next;
    if (!(e.flags & SCHEDULED) || e.due != now) {
      current = next;
      continue;
    }
    unlink_schedule(index);

    const uint32_t deadline = e.last + static_cast<uint32_t>(e.interval);
    const uint32_t remaining = deadline - now;
    const bool before_deadline = remaining != 0 && remaining < 0x80000000u;
    const bool eligible = before_deadline && e.confidence >= 2 &&
        !(e.flags & (RESIDENT | PENDING));
    if (eligible && accepted_this_call < 2) {
      if (prefetch_line(e.line << 6, 1) != 0) {
        e.flags |= PENDING;
        ++accepted_this_call;
        issued = true;
      } else {
        schedule_at(index, now + 1);
      }
    } else if (before_deadline && (e.flags & (RESIDENT | PENDING))) {
      // Retry near the deadline in case a resident line is displaced or an
      // outstanding request has not completed.
      const uint32_t step = std::min<uint32_t>(8, std::max<uint32_t>(1, remaining / 2));
      schedule_at(index, now + step);
    } else if (eligible && accepted_this_call >= 2) {
      schedule_at(index, now + 1);
    }
    current = next;
  }
  return issued;
}

bool operate_stride(uint64_t line, uint64_t ip, int &accepted_this_call) {
  const uint32_t tag = mix32(ip);
  StrideEntry &e = stride_table[tag & (STRIDE_SIZE - 1)];
  if (!e.valid || e.tag != tag) {
    e.tag = tag;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.valid = 1;
    return false;
  }

  bool issued = false;
  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(e.last_line);
  if (difference != 0 && difference >= -2147483647LL - 1 &&
      difference <= 2147483647LL) {
    const int32_t stride = static_cast<int32_t>(difference);
    if (stride == e.stride) {
      if (e.confidence < 7) ++e.confidence;
      if (e.confidence >= 2 && accepted_this_call < 2) {
        const int64_t target = static_cast<int64_t>(line) +
                               static_cast<int64_t>(stride) * 2;
        if (target >= 0 && target < (int64_t(1) << 58)) {
          const uint64_t target_line = static_cast<uint64_t>(target);
          if ((target_line >> 6) == (line >> 6) &&
              prefetch_line(target_line << 6, 1) != 0) {
            ++accepted_this_call;
            issued = true;
          }
        }
      }
    } else {
      e.stride = stride;
      e.confidence = 0;
    }
  }
  e.last_line = line;
  return issued;
}
} // namespace

void pf_init() {
  memset(rec_table, 0, sizeof(rec_table));
  memset(stride_table, 0, sizeof(stride_table));
  memset(set_history, 0, sizeof(set_history));
  for (uint32_t i = 0; i < CAL_SIZE; ++i) calendar[i] = NONE;
  history_count = 0;
  demand_ordinal = 0;
  rotation_period = 0;
  rotation_confidence = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++demand_ordinal;
  const uint64_t line = addr >> 6;
  update_rotation(static_cast<uint8_t>(line & 63u));

  const uint32_t index = get_rec_entry(line);
  learn_recurrence(index, demand_ordinal, cache_hit, useful_prefetch);

  int accepted_this_call = 0;
  const bool recurrence_issued = process_calendar(demand_ordinal,
                                                   accepted_this_call);
  if (!recurrence_issued)
    operate_stride(line, ip, accepted_this_call);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;
  const uint64_t line = addr >> 6;
  const uint32_t index = rec_index(line);
  if ((rec_table[index].flags & VALID) && rec_table[index].line == line) {
    rec_table[index].flags |= RESIDENT;
    rec_table[index].flags &= static_cast<uint8_t>(~PENDING);
  }
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const uint32_t evicted_index = rec_index(evicted_line);
    if ((rec_table[evicted_index].flags & VALID) &&
        rec_table[evicted_index].line == evicted_line)
      rec_table[evicted_index].flags &= static_cast<uint8_t>(~(RESIDENT | PENDING));
  }
}