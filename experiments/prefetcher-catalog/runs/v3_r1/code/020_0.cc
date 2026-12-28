#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 1024;
constexpr uint32_t CAL_SIZE = 256;
constexpr uint32_t STRIDE_SIZE = 1024;
constexpr uint32_t MAX_INTERVAL = 65535;
constexpr uint8_t VALID = 1u;
constexpr uint8_t SCHEDULED = 2u;
constexpr uint8_t RESIDENT = 4u;
constexpr uint8_t PENDING = 8u;
constexpr uint8_t PREFETCHED = 16u;
constexpr uint8_t TRIED = 32u;
constexpr int16_t NONE = -1;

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
  uint8_t good_streak;
  uint8_t retry;
  uint8_t flags;
};
struct StrideEntry {
  uint64_t tag;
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
    e.lead = 6;
    e.flags = VALID;
  }
  return index;
}

uint32_t recurrence_delay(const RecEntry &e) {
  if (e.interval <= 1) return 1;
  const uint32_t lead = std::min<uint32_t>(e.lead, e.interval - 1);
  return std::max<uint32_t>(1, static_cast<uint32_t>(e.interval) - lead);
}

void adapt_from_outcome(RecEntry &e, int cache_hit, int useful_prefetch) {
  if ((e.flags & PENDING) && !cache_hit) {
    const uint32_t step = std::min<uint32_t>(16,
        std::max<uint32_t>(3, e.interval / 8));
    e.lead = static_cast<uint8_t>(std::min<uint32_t>(96, e.lead + step));
    e.good_streak = 0;
  }
  if (useful_prefetch) {
    e.flags &= static_cast<uint8_t>(~PREFETCHED);
    if (e.good_streak < 7) ++e.good_streak;
    if (e.good_streak >= 2 && e.lead > 1) {
      --e.lead;
      e.good_streak = 0;
    }
  }
  e.flags &= static_cast<uint8_t>(~PENDING);
  if (cache_hit || useful_prefetch) e.flags |= RESIDENT;
}

void update_interval(RecEntry &e, uint32_t sample) {
  if (e.interval == 0) {
    e.interval = static_cast<uint16_t>(sample);
    e.confidence = 1;
    e.deviation = 0;
    // Start earlier than the parent's fixed three-access lead, while limiting
    // the initial lead so long intervals do not cause excessive residency.
    e.lead = static_cast<uint8_t>(std::min<uint32_t>(16,
        std::max<uint32_t>(6, sample / 8)));
    return;
  }

  const uint32_t estimate = e.interval;
  const uint32_t error = sample > estimate ? sample - estimate : estimate - sample;
  const uint32_t tolerance = std::max<uint32_t>(2,
      std::max<uint32_t>(estimate / 8, 2u * e.deviation + 1u));

  if (error <= tolerance) {
    e.interval = static_cast<uint16_t>((3 * estimate + sample + 2) / 4);
    e.deviation = static_cast<uint8_t>(std::min<uint32_t>(255,
        (3u * e.deviation + error + 2) / 4));
    if (e.confidence < 7) ++e.confidence;
  } else {
    // Blend quickly on a period change instead of retaining a stale schedule.
    e.interval = static_cast<uint16_t>((estimate + sample + 1) / 2);
    e.deviation = static_cast<uint8_t>(std::min<uint32_t>(255,
        (e.deviation + std::min<uint32_t>(error, 255) + 1) / 2));
    if (e.confidence > 1) --e.confidence;
    else e.confidence = 1;
  }
  if (e.interval > 1 && e.lead >= e.interval)
    e.lead = static_cast<uint8_t>(e.interval - 1);
}

void learn_recurrence(uint32_t index, uint32_t now, int cache_hit,
                      int useful_prefetch) {
  RecEntry &e = rec_table[index];
  unlink_schedule(index);
  adapt_from_outcome(e, cache_hit, useful_prefetch);
  e.flags &= static_cast<uint8_t>(~TRIED);
  e.retry = 0;

  const uint32_t delta = now - e.last;
  if (e.last != 0 && delta != 0 && delta < 0x80000000u)
    update_interval(e, std::min<uint32_t>(delta, MAX_INTERVAL));
  e.last = now;
  if (e.interval != 0)
    schedule_at(index, now + recurrence_delay(e));
}

void process_calendar(uint32_t now, int &attempts) {
  const uint32_t bucket = now & (CAL_SIZE - 1);
  int16_t current = calendar[bucket];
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
    const bool eligible = before_deadline && e.confidence >= 3 &&
        !(e.flags & (RESIDENT | PENDING | TRIED));

    if (eligible && attempts < 3) {
      ++attempts;
      if (prefetch_line(e.line << 6, 1) != 0) {
        e.flags |= PENDING | TRIED;
      } else if (remaining > 1 && e.retry == 0) {
        // Permit one retry for temporary queue pressure, never a repeated
        // sequence of attempts throughout the same recurrence interval.
        e.retry = 1;
        schedule_at(index, now + 1);
      } else {
        e.flags |= TRIED;
      }
    } else {
      // A missed deadline, resident line, or exhausted per-call budget consumes
      // this forecast. The next demand observation establishes a new interval.
      e.flags |= TRIED;
    }
    current = next;
  }
}

void operate_stride(uint64_t line, uint64_t ip, int &attempts) {
  const uint32_t index = mix32(ip) & (STRIDE_SIZE - 1);
  StrideEntry &e = stride_table[index];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(e.last_line);
  if (difference != 0 && difference >= -2147483647LL - 1 &&
      difference <= 2147483647LL) {
    const int32_t stride = static_cast<int32_t>(difference);
    if (stride == e.stride) {
      if (e.confidence < 7) ++e.confidence;
      if (e.confidence >= 2 && attempts < 3) {
        for (int d = 1; d <= 2 && attempts < 3; ++d) {
          const int64_t target = static_cast<int64_t>(line) +
                                 static_cast<int64_t>(stride) * d;
          if (target < 0 || target >= (int64_t(1) << 58)) break;
          const uint64_t target_line = static_cast<uint64_t>(target);
          if ((target_line >> 6) != (line >> 6)) break;
          ++attempts;
          if (prefetch_line(target_line << 6, 1) == 0) break;
        }
      }
    } else {
      e.stride = stride;
      e.confidence = 0;
    }
  }
  e.last_line = line;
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

  int attempts = 0;
  process_calendar(demand_ordinal, attempts);
  // Stride is a bounded supporting predictor; recurrence forecasts are
  // processed first and share a strict per-load request-attempt budget.
  operate_stride(line, ip, attempts);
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
    if (prefetch) e.flags |= PREFETCHED;
    else e.flags &= static_cast<uint8_t>(~PREFETCHED);
  }

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const uint32_t evicted_index = rec_index(evicted_line);
    if ((rec_table[evicted_index].flags & VALID) &&
        rec_table[evicted_index].line == evicted_line) {
      RecEntry &e = rec_table[evicted_index];
      if (e.flags & PREFETCHED) {
        if (e.lead > 1) --e.lead;
        if (e.confidence > 1) --e.confidence;
        e.good_streak = 0;
        e.flags &= static_cast<uint8_t>(~PREFETCHED);
      }
      e.flags &= static_cast<uint8_t>(~(RESIDENT | PENDING));
    }
  }
}