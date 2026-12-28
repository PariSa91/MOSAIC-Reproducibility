#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 1024;
constexpr uint32_t CAL_SIZE = 256;
constexpr uint32_t STRIDE_SIZE = 128;
constexpr int16_t NONE = -1;
constexpr uint8_t VALID = 1u;
constexpr uint8_t SCHEDULED = 2u;
constexpr uint8_t RESIDENT = 4u;
constexpr uint8_t PENDING = 8u;
constexpr uint32_t MAX_INTERVAL = 65535u;
constexpr uint32_t MAX_LEAD = 64u;

#pragma pack(push, 1)
struct RecEntry {
  uint64_t line;
  uint32_t last;
  uint32_t due;
  uint16_t interval;
  int16_t next;
  uint8_t lead;
  uint8_t confidence;
  uint8_t deviation;
  uint8_t flags;
  uint8_t late_mark;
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
uint8_t refusal_cooldown;
uint8_t refusal_streak;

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

uint32_t recurrence_lead(const RecEntry &e) {
  if (e.interval <= 1) return 0;
  uint32_t lead = e.lead;
  if (lead == 0) {
    // Initial lead grows with the observed reuse interval rather than being
    // a fixed number of demand events for every line.
    lead = std::max<uint32_t>(2, e.interval / 16);
    lead = std::min<uint32_t>(lead, MAX_LEAD);
  }
  return std::min<uint32_t>(lead, e.interval - 1);
}

void note_late(RecEntry &e) {
  if (e.late_mark) return;
  e.late_mark = 1;
  const uint32_t step = std::max<uint32_t>(2, static_cast<uint32_t>(e.lead) / 2);
  e.lead = static_cast<uint8_t>(std::min<uint32_t>(MAX_LEAD,
      std::max<uint32_t>(e.lead, 2) + step));
}

void note_timely(RecEntry &e) {
  e.late_mark = 0;
  if (e.lead > 2) --e.lead;
}

void learn_recurrence(uint32_t index, uint32_t now) {
  RecEntry &e = rec_table[index];
  unlink_schedule(index);
  e.flags &= static_cast<uint8_t>(~PENDING);

  const uint32_t delta = now - e.last;
  if (e.last != 0 && delta != 0 && delta < 0x80000000u) {
    const uint32_t sample = std::min<uint32_t>(delta, MAX_INTERVAL);
    if (e.interval == 0) {
      e.interval = static_cast<uint16_t>(sample);
      e.confidence = 1;
      e.deviation = 0;
    } else {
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
        // Replace a stale period promptly, but require renewed agreement.
        e.interval = static_cast<uint16_t>(sample);
        e.deviation = static_cast<uint8_t>(std::min<uint32_t>(255, error));
        e.confidence = 1;
        e.late_mark = 0;
      }
    }
  }
  e.last = now;

  if (e.interval != 0) {
    const uint32_t lead = recurrence_lead(e);
    const uint32_t delay = std::max<uint32_t>(1, e.interval - lead);
    schedule_at(index, now + delay);
  }
}

void register_refusal() {
  if (refusal_streak < 8) ++refusal_streak;
  const uint32_t cooldown = std::min<uint32_t>(16, 2u + 2u * refusal_streak);
  refusal_cooldown = static_cast<uint8_t>(cooldown);
}

void register_accept() {
  refusal_streak = 0;
  if (refusal_cooldown > 0) --refusal_cooldown;
}

void process_calendar(uint32_t now, int &accepted) {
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
    bool attempted = false;

    if (before_deadline && e.confidence >= 3 &&
        !(e.flags & (RESIDENT | PENDING))) {
      if (refusal_cooldown != 0 || accepted >= 3) {
        const uint32_t wait = refusal_cooldown != 0 ? refusal_cooldown : 1;
        if (remaining > wait)
          schedule_at(index, now + wait);
        else
          schedule_at(index, now + std::max<uint32_t>(1, e.interval - recurrence_lead(e)));
      } else {
        attempted = true;
        const uint64_t address = e.line << 6;
        if (prefetch_line(address, 1) != 0) {
          e.flags |= PENDING;
          ++accepted;
          register_accept();
        } else {
          register_refusal();
          const uint32_t wait = refusal_cooldown;
          if (remaining > wait)
            schedule_at(index, now + wait);
          else
            schedule_at(index, now + std::max<uint32_t>(1, e.interval - recurrence_lead(e)));
        }
      }
    }

    if (!(e.flags & SCHEDULED)) {
      if (attempted && (e.flags & PENDING)) {
        // Continue tracking the predicted next recurrence, but do not issue
        // again while this request remains outstanding.
        schedule_at(index, now + std::max<uint32_t>(1, e.interval));
      } else if (before_deadline) {
        schedule_at(index, now + std::max<uint32_t>(1, e.interval - recurrence_lead(e)));
      } else {
        if (e.confidence > 0) --e.confidence;
        schedule_at(index, now + std::max<uint32_t>(1, e.interval));
      }
    }
    current = next;
  }
}

void operate_stride(uint64_t line, uint64_t ip, int &accepted) {
  const uint32_t tag = mix32(ip);
  StrideEntry &e = stride_table[tag & (STRIDE_SIZE - 1)];
  if (!e.valid || e.tag != tag) {
    e.tag = tag;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    e.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(e.last_line);
  if (difference != 0 && difference >= INT32_MIN && difference <= INT32_MAX) {
    const int32_t stride = static_cast<int32_t>(difference);
    if (stride == e.stride) {
      if (e.confidence < 7) ++e.confidence;
      const uint32_t ri = rec_index(line);
      const bool recurrence_known = (rec_table[ri].flags & VALID) &&
          rec_table[ri].line == line && rec_table[ri].confidence >= 3;
      // A deliberately small support path: recurrence remains the primary
      // rule, while unknown lines can still benefit from a stable PC stride.
      if (!recurrence_known && e.confidence >= 2 &&
          refusal_cooldown == 0 && accepted < 3) {
        for (int d = 1; d <= 2 && accepted < 3; ++d) {
          const int64_t target = static_cast<int64_t>(line) +
                                 static_cast<int64_t>(stride) * d;
          if (target < 0 || target >= (int64_t(1) << 58)) break;
          const uint64_t target_line = static_cast<uint64_t>(target);
          if ((target_line >> 6) != (line >> 6)) break;
          if (prefetch_line(target_line << 6, 1) != 0) {
            ++accepted;
            register_accept();
          } else {
            register_refusal();
            break;
          }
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
  refusal_cooldown = 0;
  refusal_streak = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  if (refusal_cooldown > 0) --refusal_cooldown;
  ++demand_ordinal;
  const uint64_t line = addr >> 6;
  const uint32_t index = get_rec_entry(line);
  RecEntry &e = rec_table[index];

  if ((e.flags & PENDING) && !cache_hit && !useful_prefetch)
    note_late(e);
  if (useful_prefetch) {
    note_timely(e);
    if (e.confidence < 7) ++e.confidence;
  }
  if (cache_hit || useful_prefetch) e.flags |= RESIDENT;

  learn_recurrence(index, demand_ordinal);
  int accepted = 0;
  process_calendar(demand_ordinal, accepted);
  operate_stride(line, ip, accepted);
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