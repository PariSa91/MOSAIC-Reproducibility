#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 512;
constexpr uint32_t CAL_SIZE = 256;
constexpr uint32_t STRIDE_SIZE = 128;
constexpr int16_t NONE = -1;
constexpr uint8_t VALID = 1u;
constexpr uint8_t SCHEDULED = 2u;
constexpr uint8_t RESIDENT = 4u;
constexpr uint8_t PENDING = 8u;
constexpr uint32_t MAX_INTERVAL = 65535u;
constexpr uint32_t SETS = 64;
constexpr uint32_t WAYS = 12;

#pragma pack(push, 1)
struct RecEntry {
  uint64_t line;
  uint32_t last;
  uint32_t due;
  uint32_t deadline;
  uint16_t interval;
  int16_t next;
  uint8_t confidence;
  uint8_t flags;
};
struct StrideEntry {
  uint32_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};
struct SlotEntry {
  uint64_t line;
  uint32_t inserted_at;
  uint8_t valid;
};
#pragma pack(pop)

RecEntry rec_table[REC_SIZE];
int16_t calendar[CAL_SIZE];
StrideEntry stride_table[STRIDE_SIZE];
SlotEntry slots[SETS][WAYS];
uint32_t set_fill_count[SETS];
uint32_t set_last_fill_ordinal[SETS];
uint16_t set_demands_per_fill_q8[SETS];
uint16_t set_lifetime_fills_q8[SETS];
uint32_t demand_ordinal;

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
      *link = rec_table[static_cast<uint32_t>(*link)].next;
      break;
    }
    link = &rec_table[static_cast<uint32_t>(*link)].next;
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

uint32_t lead_for(uint16_t interval) {
  if (interval <= 1) return 0;
  uint32_t lead = std::max<uint32_t>(3, static_cast<uint32_t>(interval) / 5);
  lead = std::min<uint32_t>(20, lead);
  return std::min<uint32_t>(lead, static_cast<uint32_t>(interval) - 1);
}

uint32_t due_for(uint32_t deadline, uint16_t interval) {
  const uint32_t lead = lead_for(interval);
  return deadline - lead;
}

// Convert the set's measured replacement lifetime into an approximate number
// of global demand events for which a newly admitted L1 line can survive.
uint32_t survival_horizon(uint32_t set) {
  const uint32_t fills_q8 = set_lifetime_fills_q8[set];
  const uint32_t demands_q8 = set_demands_per_fill_q8[set];
  uint64_t horizon = (static_cast<uint64_t>(fills_q8) * demands_q8) >> 16;
  if (horizon == 0) horizon = 1;
  return static_cast<uint32_t>(std::min<uint64_t>(horizon, 65535));
}

bool line_is_resident(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line & (SETS - 1));
  for (uint32_t way = 0; way < WAYS; ++way)
    if (slots[set][way].valid && slots[set][way].line == line) return true;
  return false;
}

// Placement is decided by measured set turnover, not merely by predictor
// confidence. A short-lived but plausible line is sent to L2 instead.
bool issue_candidate(uint64_t line, uint32_t remaining, uint8_t confidence,
                     uint32_t rec_idx) {
  if (line_is_resident(line)) return false;
  RecEntry &r = rec_table[rec_idx];
  if ((r.flags & VALID) && r.line == line && (r.flags & PENDING)) return false;

  const uint32_t set = static_cast<uint32_t>(line & (SETS - 1));
  const uint32_t horizon = survival_horizon(set);
  const bool survives = horizon >= remaining + 2;
  if (!survives && confidence < 3) return false;

  const int accepted = prefetch_line(line << 6, survives ? 1 : 0);
  if (accepted == 0) return false;
  if ((r.flags & VALID) && r.line == line) r.flags |= PENDING;
  return true;
}

void learn_recurrence(uint32_t index, uint32_t now, int cache_hit,
                      int useful_prefetch) {
  RecEntry &e = rec_table[index];
  unlink_schedule(index);
  e.flags &= static_cast<uint8_t>(~PENDING);
  if (cache_hit || useful_prefetch) e.flags |= RESIDENT;
  else e.flags &= static_cast<uint8_t>(~RESIDENT);

  const uint32_t delta = now - e.last;
  if (e.last != 0 && delta != 0 && delta < 0x80000000u) {
    const uint32_t sample = std::min<uint32_t>(delta, MAX_INTERVAL);
    if (e.interval == 0) {
      e.interval = static_cast<uint16_t>(sample);
      e.confidence = 1;
    } else {
      const uint32_t old = e.interval;
      const uint32_t error = sample > old ? sample - old : old - sample;
      const uint32_t tolerance = std::max<uint32_t>(2, old / 10);
      if (error <= tolerance) {
        e.interval = static_cast<uint16_t>((3 * old + sample + 2) / 4);
        if (e.confidence < 7) ++e.confidence;
      } else {
        e.interval = static_cast<uint16_t>(sample);
        e.confidence = 1;
      }
    }
  }
  e.last = now;
  if (e.interval != 0) {
    e.deadline = now + e.interval;
    schedule_at(index, due_for(e.deadline, e.interval));
  }
}

bool process_calendar(uint32_t now) {
  const uint32_t bucket = now & (CAL_SIZE - 1);
  int16_t current = calendar[bucket];
  int requests = 0;
  bool recurrence_candidate = false;

  while (current != NONE) {
    const uint32_t index = static_cast<uint32_t>(current);
    RecEntry &e = rec_table[index];
    const int16_t next = e.next;
    if (!(e.flags & SCHEDULED) || e.due != now) {
      current = next;
      continue;
    }
    unlink_schedule(index);

    const uint32_t remaining = e.deadline - now;
    const bool before_deadline = remaining != 0 && remaining < 0x80000000u;
    if (before_deadline && e.confidence >= 2 &&
        !(e.flags & (RESIDENT | PENDING))) {
      recurrence_candidate = true;
      if (requests < 2 && issue_candidate(e.line, remaining, e.confidence, index))
        ++requests;
    }

    // Preserve periodic prediction while allowing a demand observation to
    // replace the schedule with a newly learned interval at any time.
    if (e.interval != 0) {
      e.deadline += e.interval;
      uint32_t next_due = due_for(e.deadline, e.interval);
      if (static_cast<int32_t>(next_due - now) <= 0) next_due = now + 1;
      schedule_at(index, next_due);
    }
    current = next;
  }
  return recurrence_candidate || requests != 0;
}

bool operate_stride(uint64_t line, uint64_t ip) {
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
      const uint32_t ri = rec_index(line);
      const bool recurrence_known = (rec_table[ri].flags & VALID) &&
          rec_table[ri].line == line && rec_table[ri].confidence >= 2;
      if (!recurrence_known && e.confidence >= 2) {
        const int64_t target = static_cast<int64_t>(line) +
                               static_cast<int64_t>(stride) * 2;
        if (target >= 0 && target < (int64_t(1) << 58)) {
          const uint64_t target_line = static_cast<uint64_t>(target);
          if ((target_line >> 6) == (line >> 6)) {
            const uint32_t target_idx = rec_index(target_line);
            issued = issue_candidate(target_line, 2, e.confidence, target_idx);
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
  memset(slots, 0, sizeof(slots));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(set_last_fill_ordinal, 0, sizeof(set_last_fill_ordinal));
  for (uint32_t i = 0; i < CAL_SIZE; ++i) calendar[i] = NONE;
  for (uint32_t s = 0; s < SETS; ++s) {
    set_demands_per_fill_q8[s] = 8 * 256;
    set_lifetime_fills_q8[s] = 8 * 256;
  }
  demand_ordinal = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++demand_ordinal;
  const uint64_t line = addr >> 6;
  const uint32_t index = get_rec_entry(line);
  learn_recurrence(index, demand_ordinal, cache_hit, useful_prefetch);
  const bool recurrence_due = process_calendar(demand_ordinal);
  if (!recurrence_due) operate_stride(line, ip);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)prefetch;
  if (set < 0 || set >= static_cast<int>(SETS) ||
      way < 0 || way >= static_cast<int>(WAYS)) return;
  const uint32_t s = static_cast<uint32_t>(set);
  const uint32_t w = static_cast<uint32_t>(way);
  SlotEntry &slot = slots[s][w];

  if (evicted_addr != 0 && slot.valid &&
      slot.line == (evicted_addr >> 6)) {
    const uint32_t elapsed = set_fill_count[s] - slot.inserted_at;
    const uint32_t sample_q8 = std::min<uint32_t>(65535, std::max<uint32_t>(1, elapsed) * 256);
    set_lifetime_fills_q8[s] = static_cast<uint16_t>(
        (7u * set_lifetime_fills_q8[s] + sample_q8 + 4) / 8);
    const uint32_t old_idx = rec_index(slot.line);
    if ((rec_table[old_idx].flags & VALID) && rec_table[old_idx].line == slot.line)
      rec_table[old_idx].flags &= static_cast<uint8_t>(~RESIDENT);
  }

  ++set_fill_count[s];
  if (set_last_fill_ordinal[s] != 0) {
    uint32_t delta = demand_ordinal - set_last_fill_ordinal[s];
    delta = std::max<uint32_t>(1, std::min<uint32_t>(255, delta));
    const uint32_t sample_q8 = delta * 256;
    set_demands_per_fill_q8[s] = static_cast<uint16_t>(
        (7u * set_demands_per_fill_q8[s] + sample_q8 + 4) / 8);
  }
  set_last_fill_ordinal[s] = demand_ordinal;
  slot.line = addr >> 6;
  slot.inserted_at = set_fill_count[s];
  slot.valid = 1;

  const uint32_t new_idx = rec_index(slot.line);
  if ((rec_table[new_idx].flags & VALID) && rec_table[new_idx].line == slot.line) {
    rec_table[new_idx].flags |= RESIDENT;
    rec_table[new_idx].flags &= static_cast<uint8_t>(~PENDING);
  }
}