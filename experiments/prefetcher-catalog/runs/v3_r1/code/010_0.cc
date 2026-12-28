#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 512;
constexpr uint32_t CAL_SIZE = 256;
constexpr uint32_t STRIDE_SIZE = 128;
constexpr uint32_t SETS = 64;
constexpr uint32_t WAYS = 12;
constexpr int16_t NONE = -1;
constexpr uint8_t VALID = 1u;
constexpr uint8_t SCHEDULED = 2u;
constexpr uint8_t RESIDENT = 4u;
constexpr uint8_t PENDING = 8u;
constexpr uint32_t MAX_INTERVAL = 65535u;

#pragma pack(push, 1)
struct RecEntry {
  uint64_t line;
  uint32_t last;
  uint32_t due;
  uint32_t deadline;
  uint16_t interval;
  int16_t next;
  uint8_t confidence;
  uint8_t lead_extra;
  uint8_t flags;
};
struct StrideEntry {
  uint64_t tag;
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

bool line_is_resident(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line & (SETS - 1));
  for (uint32_t way = 0; way < WAYS; ++way)
    if (slots[set][way].valid && slots[set][way].line == line) return true;
  return false;
}

uint32_t lead_for(const RecEntry &e) {
  if (e.interval <= 1) return 0;
  uint32_t lead = std::max<uint32_t>(3, static_cast<uint32_t>(e.interval) / 5);
  lead = std::min<uint32_t>(20, lead);
  lead = std::min<uint32_t>(40, lead + e.lead_extra);
  return std::min<uint32_t>(lead, static_cast<uint32_t>(e.interval) - 1);
}

bool issue_candidate(uint64_t line, uint32_t rec_idx) {
  if (line_is_resident(line)) return false;
  RecEntry &r = rec_table[rec_idx];
  if ((r.flags & VALID) && r.line == line && (r.flags & PENDING)) return false;
  if (prefetch_line(line << 6, 1) == 0) return false;
  if ((r.flags & VALID) && r.line == line) r.flags |= PENDING;
  return true;
}

void learn_recurrence(uint32_t index, uint32_t now, int cache_hit,
                      int useful_prefetch) {
  RecEntry &e = rec_table[index];

  // A demand that arrives while the previous request is still pending is a
  // direct signal that this line needs a longer lead next time.
  if ((e.flags & PENDING) && !cache_hit) {
    e.flags &= static_cast<uint8_t>(~PENDING);
    if (e.lead_extra < 20) e.lead_extra = static_cast<uint8_t>(e.lead_extra + 2);
  } else if (useful_prefetch && e.lead_extra != 0) {
    --e.lead_extra;
  }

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
      const uint32_t tolerance = std::max<uint32_t>(2, old / 8);
      if (error <= tolerance) {
        e.interval = static_cast<uint16_t>((old + sample + 1) / 2);
        if (e.confidence < 7) ++e.confidence;
      } else {
        // Replace stale phase history quickly rather than averaging across
        // a changed access period.
        e.interval = static_cast<uint16_t>(sample);
        e.confidence = 1;
      }
    }
  }
  e.last = now;

  if (e.interval >= 3 && e.confidence >= 1) {
    const uint32_t lead = lead_for(e);
    e.deadline = now + e.interval;
    schedule_at(index, e.deadline - lead);
  }
}

int process_calendar(uint32_t now) {
  const uint32_t bucket = now & (CAL_SIZE - 1);
  int16_t current = calendar[bucket];
  int issued = 0;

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
    if (remaining != 0 && remaining < 0x80000000u &&
        e.confidence >= 2 && !(e.flags & (RESIDENT | PENDING))) {
      if (issued < 2 && issue_candidate(e.line, index)) ++issued;
    }

    // Deliberately do not roll this forecast forward. A new demand observation
    // is required before this line can create another recurrence prediction.
    current = next;
  }
  return issued;
}

bool operate_stride(uint64_t line, uint64_t ip) {
  const uint32_t index = mix32(ip) & (STRIDE_SIZE - 1);
  StrideEntry &e = stride_table[index];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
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
            const uint32_t ri = rec_index(target_line);
            issued = issue_candidate(target_line, ri);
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
  for (uint32_t i = 0; i < CAL_SIZE; ++i) calendar[i] = NONE;
  demand_ordinal = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++demand_ordinal;
  const uint64_t line = addr >> 6;
  const uint32_t index = get_rec_entry(line);
  learn_recurrence(index, demand_ordinal, cache_hit, useful_prefetch);

  const int recurrence_issued = process_calendar(demand_ordinal);
  // Preserve the stride path as support for lines without a successful
  // recurrence request, rather than allowing a failed recurrence to suppress it.
  if (recurrence_issued == 0) operate_stride(line, ip);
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
    const uint32_t old_idx = rec_index(slot.line);
    if ((rec_table[old_idx].flags & VALID) &&
        rec_table[old_idx].line == slot.line)
      rec_table[old_idx].flags &= static_cast<uint8_t>(~RESIDENT);
  }

  slot.line = addr >> 6;
  slot.valid = 1;
  const uint32_t new_idx = rec_index(slot.line);
  if ((rec_table[new_idx].flags & VALID) &&
      rec_table[new_idx].line == slot.line) {
    rec_table[new_idx].flags |= RESIDENT;
    rec_table[new_idx].flags &= static_cast<uint8_t>(~PENDING);
  }
}