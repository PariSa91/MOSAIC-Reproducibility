#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 1024;
constexpr uint32_t CAL_SIZE = 256;
constexpr uint32_t STRIDE_SIZE = 256;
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
  uint16_t interval;
  int16_t next;
  uint8_t confidence;
  uint8_t deviation;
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

// Lead is expressed in intervening L1D demand events. Longer, stable
// recurrence intervals get more time for the request to reach the L1D.
uint32_t lead_for(uint16_t interval) {
  if (interval <= 1) return 0;
  uint32_t lead = std::max<uint32_t>(3, static_cast<uint32_t>(interval) / 4);
  lead = std::min<uint32_t>(24, lead);
  return std::min<uint32_t>(lead, static_cast<uint32_t>(interval) - 1);
}

void learn_recurrence(uint32_t index, uint32_t now, int cache_hit,
                      int useful_prefetch) {
  RecEntry &e = rec_table[index];
  unlink_schedule(index);

  if (useful_prefetch && e.confidence < 7) ++e.confidence;
  e.flags &= static_cast<uint8_t>(~PENDING);
  if (cache_hit || useful_prefetch) e.flags |= RESIDENT;

  const uint32_t delta = now - e.last;
  if (e.last != 0 && delta != 0 && delta < 0x80000000u) {
    const uint32_t sample = std::min<uint32_t>(delta, MAX_INTERVAL);
    if (e.interval == 0) {
      e.interval = static_cast<uint16_t>(sample);
      e.confidence = std::max<uint8_t>(e.confidence, 1);
      e.deviation = 0;
    } else {
      const uint32_t estimate = e.interval;
      const uint32_t error = sample > estimate ? sample - estimate : estimate - sample;
      uint32_t tolerance = std::max<uint32_t>(2, estimate / 10);
      tolerance = std::max<uint32_t>(tolerance, 2u * e.deviation + 1u);
      if (error <= tolerance) {
        e.interval = static_cast<uint16_t>((3 * estimate + sample + 2) / 4);
        e.deviation = static_cast<uint8_t>(std::min<uint32_t>(255,
            (3u * e.deviation + error + 2) / 4));
        if (e.confidence < 7) ++e.confidence;
      } else {
        // Replace a stale period promptly; require new agreement before use.
        e.interval = static_cast<uint16_t>(sample);
        e.deviation = static_cast<uint8_t>(std::min<uint32_t>(255, error));
        e.confidence = 1;
      }
    }
  }
  e.last = now;

  if (e.interval != 0) {
    const uint32_t lead = lead_for(e.interval);
    const uint32_t delay = std::max<uint32_t>(1, e.interval - lead);
    schedule_at(index, now + delay);
  }
}

// Issues at most one recurrence request per demand call. Even when a due
// entry cannot be issued, advance its calendar rather than retrying every load.
bool process_calendar(uint32_t now) {
  const uint32_t bucket = now & (CAL_SIZE - 1);
  int16_t current = calendar[bucket];
  bool attempted = false;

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

    if (!attempted && before_deadline && e.confidence >= 2 &&
        !(e.flags & (RESIDENT | PENDING))) {
      attempted = true;
      if (prefetch_line(e.line << 6, 1) != 0) e.flags |= PENDING;
    }

    const uint32_t delay = std::max<uint32_t>(1,
        static_cast<uint32_t>(e.interval) - lead_for(e.interval));
    schedule_at(index, now + delay);
    if (!before_deadline && e.confidence > 0) --e.confidence;
    current = next;
  }
  return attempted;
}

// A narrowly limited support path for PCs/lines without a confident recurrence.
// It contributes at most one request and never crosses a 4 KiB page boundary.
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
  if (difference != 0 && difference >= INT32_MIN && difference <= INT32_MAX) {
    const int32_t stride = static_cast<int32_t>(difference);
    if (stride == e.stride) {
      if (e.confidence < 7) ++e.confidence;
      const uint32_t ri = rec_index(line);
      const bool recurrence_known = (rec_table[ri].flags & VALID) &&
          rec_table[ri].line == line && rec_table[ri].confidence >= 2;
      if (!recurrence_known && e.confidence >= 2) {
        // Two strides of lead without issuing a burst of adjacent requests.
        const int64_t target = static_cast<int64_t>(line) +
                               static_cast<int64_t>(stride) * 2;
        if (target >= 0 && target < (int64_t(1) << 58)) {
          const uint64_t target_line = static_cast<uint64_t>(target);
          if ((target_line >> 6) == (line >> 6))
            issued = prefetch_line(target_line << 6, 1) != 0;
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
  const bool recurrence_attempted = process_calendar(demand_ordinal);
  if (!recurrence_attempted) operate_stride(line, ip);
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
        rec_table[evicted_index].line == evicted_line) {
      rec_table[evicted_index].flags &= static_cast<uint8_t>(~RESIDENT);
    }
  }
}