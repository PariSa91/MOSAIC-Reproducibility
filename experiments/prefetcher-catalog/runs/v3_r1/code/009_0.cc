#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 512;
constexpr uint32_t CAL_SIZE = 512;
constexpr uint32_t STRIDE_SIZE = 128;
constexpr uint32_t SETS = 64;
constexpr uint32_t WAYS = 12;
constexpr int16_t NONE = -1;
constexpr uint8_t VALID = 1u;
constexpr uint8_t SCHEDULED = 2u;
constexpr uint8_t PENDING = 4u;
constexpr uint8_t RESIDENT = 8u;
constexpr uint8_t SEEN = 16u;

#pragma pack(push, 1)
struct RecEntry {
  uint64_t line;
  uint32_t last;
  uint32_t deadline;
  uint16_t interval;
  int16_t next;
  uint8_t confidence;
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
struct SlotEntry {
  uint64_t line;
  uint8_t valid;
};
#pragma pack(pop)

RecEntry rec_table[REC_SIZE];
int16_t calendar[CAL_SIZE];
StrideEntry stride_table[STRIDE_SIZE];
SlotEntry slots[SETS][WAYS];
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
  int16_t *link = &calendar[e.deadline /* replaced below */ & (CAL_SIZE - 1)];
  // The due time is stored separately from the recurrence deadline in next_due.
  (void)link;
}

// A separate due field keeps the wheel bucket independent of the predicted
// recurrence deadline.
uint32_t due_time[REC_SIZE];

void unlink_entry(uint32_t index) {
  RecEntry &e = rec_table[index];
  if (!(e.flags & SCHEDULED)) return;
  int16_t *link = &calendar[due_time[index] & (CAL_SIZE - 1)];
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

void schedule_entry(uint32_t index, uint32_t due) {
  RecEntry &e = rec_table[index];
  unlink_entry(index);
  due_time[index] = due;
  const uint32_t bucket = due & (CAL_SIZE - 1);
  e.next = calendar[bucket];
  calendar[bucket] = static_cast<int16_t>(index);
  e.flags |= SCHEDULED;
}

uint32_t get_rec_entry(uint64_t line) {
  const uint32_t index = rec_index(line);
  RecEntry &e = rec_table[index];
  if (!(e.flags & VALID) || e.line != line) {
    unlink_entry(index);
    memset(&e, 0, sizeof(e));
    due_time[index] = 0;
    e.line = line;
    e.next = NONE;
    e.flags = VALID;
  }
  return index;
}

uint32_t initial_lead(uint16_t interval) {
  if (interval <= 1) return 0;
  uint32_t lead = std::max<uint32_t>(3, static_cast<uint32_t>(interval) / 3);
  lead = std::min<uint32_t>(32, lead);
  return std::min<uint32_t>(lead, static_cast<uint32_t>(interval) - 1);
}

bool line_is_resident(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line & (SETS - 1));
  for (uint32_t way = 0; way < WAYS; ++way)
    if (slots[set][way].valid && slots[set][way].line == line) return true;
  return false;
}

bool issue_recurrence(uint32_t index) {
  RecEntry &e = rec_table[index];
  if (line_is_resident(e.line) || (e.flags & PENDING)) return false;
  if (prefetch_line(e.line << 6, 1) == 0) return false;
  e.flags |= PENDING;
  return true;
}

// Process only predictions due on this demand ordinal. A prediction is
// deliberately consumed once; it is re-armed only by a real demand access.
bool process_due(uint32_t now) {
  const uint32_t bucket = now & (CAL_SIZE - 1);
  int16_t current = calendar[bucket];
  bool attempted = false;
  while (current != NONE) {
    const uint32_t index = static_cast<uint32_t>(current);
    RecEntry &e = rec_table[index];
    const int16_t next = e.next;
    if ((e.flags & SCHEDULED) && due_time[index] == now) {
      unlink_entry(index);
      const uint32_t remaining = e.deadline - now;
      if (remaining != 0 && remaining < 0x80000000u &&
          e.confidence >= 2 && !(e.flags & (RESIDENT | PENDING))) {
        attempted = true;
        issue_recurrence(index);
      }
    }
    current = next;
  }
  return attempted;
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
      if (e.confidence >= 2) {
        const int64_t target = static_cast<int64_t>(line) +
                               static_cast<int64_t>(stride) * 2;
        if (target >= 0 && target < (int64_t(1) << 58)) {
          const uint64_t target_line = static_cast<uint64_t>(target);
          if ((target_line >> 6) == (line >> 6)) {
            const uint32_t ri = get_rec_entry(target_line);
            RecEntry &r = rec_table[ri];
            if (!line_is_resident(target_line) && !(r.flags & PENDING) &&
                prefetch_line(target_line << 6, 1) != 0) {
              r.flags |= PENDING;
              issued = true;
            }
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

void update_recurrence(uint32_t index, uint32_t now, int cache_hit,
                       int useful_prefetch) {
  RecEntry &e = rec_table[index];
  const bool was_pending = (e.flags & PENDING) != 0;
  unlink_entry(index);

  // A demand miss while this line is pending is evidence that the forecast
  // arrived too late (or has not arrived yet), so move the next forecast
  // earlier for this line. A successful prefetched hit confirms the signal.
  if (was_pending && !cache_hit && !useful_prefetch && e.interval > 1) {
    uint32_t lead = e.lead ? e.lead : initial_lead(e.interval);
    lead += std::max<uint32_t>(2, static_cast<uint32_t>(e.interval) / 8);
    lead = std::min<uint32_t>(lead, 96);
    lead = std::min<uint32_t>(lead, static_cast<uint32_t>(e.interval) - 1);
    e.lead = static_cast<uint8_t>(lead);
  }
  e.flags &= static_cast<uint8_t>(~PENDING);
  if (cache_hit || useful_prefetch) e.flags |= RESIDENT;
  else e.flags &= static_cast<uint8_t>(~RESIDENT);

  if (e.flags & SEEN) {
    const uint32_t sample = now - e.last;
    if (sample != 0 && sample < 0x80000000u) {
      const uint16_t bounded = static_cast<uint16_t>(std::min<uint32_t>(sample, 65535));
      if (e.interval == 0) {
        e.interval = bounded;
        e.confidence = 1;
        e.lead = static_cast<uint8_t>(initial_lead(e.interval));
      } else {
        const uint32_t old = e.interval;
        const uint32_t error = sample > old ? sample - old : old - sample;
        const uint32_t tolerance = std::max<uint32_t>(2, old / 8);
        if (error <= tolerance) {
          e.interval = static_cast<uint16_t>((7 * old + bounded + 4) / 8);
          if (e.confidence < 7) ++e.confidence;
        } else {
          e.interval = bounded;
          e.confidence = 1;
          e.lead = static_cast<uint8_t>(initial_lead(e.interval));
        }
      }
    }
  }

  e.last = now;
  e.flags |= SEEN;
  if (e.interval > 1 && e.confidence >= 2) {
    uint32_t lead = e.lead ? e.lead : initial_lead(e.interval);
    lead = std::min<uint32_t>(lead, static_cast<uint32_t>(e.interval) - 1);
    e.lead = static_cast<uint8_t>(lead);
    uint32_t due = now + e.interval - lead;
    if (static_cast<int32_t>(due - now) <= 0) due = now + 1;
    e.deadline = now + e.interval;
    schedule_entry(index, due);
  }
}
} // namespace

void pf_init() {
  memset(rec_table, 0, sizeof(rec_table));
  memset(due_time, 0, sizeof(due_time));
  memset(stride_table, 0, sizeof(stride_table));
  memset(slots, 0, sizeof(slots));
  for (uint32_t i = 0; i < CAL_SIZE; ++i) calendar[i] = NONE;
  demand_ordinal = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++demand_ordinal;
  const uint64_t line = addr >> 6;
  const uint32_t index = get_rec_entry(line);
  update_recurrence(index, demand_ordinal, cache_hit, useful_prefetch);
  const bool recurrence_attempted = process_due(demand_ordinal);
  if (!recurrence_attempted) operate_stride(line, ip);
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
    const uint32_t old_index = rec_index(slot.line);
    RecEntry &old = rec_table[old_index];
    if ((old.flags & VALID) && old.line == slot.line)
      old.flags &= static_cast<uint8_t>(~RESIDENT);
  }

  slot.line = addr >> 6;
  slot.valid = 1;
  const uint32_t index = rec_index(slot.line);
  RecEntry &e = rec_table[index];
  if ((e.flags & VALID) && e.line == slot.line) {
    e.flags |= RESIDENT;
    e.flags &= static_cast<uint8_t>(~PENDING);
  }
}