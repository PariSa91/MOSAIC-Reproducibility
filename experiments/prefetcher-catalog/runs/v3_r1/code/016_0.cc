#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 1024;
constexpr uint32_t CAL_SIZE = 256;
constexpr uint32_t STRIDE_SIZE = 128;
constexpr uint32_t HISTORY_SIZE = 256;
constexpr uint32_t RECENT_SIZE = 128;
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
  uint8_t flags;
};
struct StrideEntry {
  uint32_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};
struct RecentRequest {
  uint64_t line;
  uint32_t last_issue;
  uint8_t valid;
};
#pragma pack(pop)

RecEntry rec_table[REC_SIZE];
int16_t calendar[CAL_SIZE];
StrideEntry stride_table[STRIDE_SIZE];
RecentRequest recent_requests[RECENT_SIZE];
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

uint32_t recurrence_lead(uint16_t interval) {
  if (interval <= 1) return 0;
  uint32_t lead = std::max<uint32_t>(3, static_cast<uint32_t>(interval) / 4);
  lead = std::min<uint32_t>(24, lead);
  return std::min<uint32_t>(lead, static_cast<uint32_t>(interval) - 1);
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
  unlink_schedule(index);
  if (useful_prefetch && e.confidence < 7) ++e.confidence;
  if (cache_hit || useful_prefetch) e.flags |= RESIDENT;
  else e.flags &= static_cast<uint8_t>(~RESIDENT);

  const uint32_t delta = now - e.last;
  if (e.last != 0 && delta != 0 && delta < 0x80000000u)
    update_interval(e, std::min<uint32_t>(delta, MAX_INTERVAL));
  e.last = now;
  if (e.interval != 0) {
    const uint32_t delay = std::max<uint32_t>(1,
        static_cast<uint32_t>(e.interval) - recurrence_lead(e.interval));
    schedule_at(index, now + delay);
  }
}

uint8_t history_back(uint32_t back) {
  return set_history[(history_count - 1 - back) & (HISTORY_SIZE - 1)];
}

void update_rotation(uint8_t set) {
  set_history[history_count & (HISTORY_SIZE - 1)] = set;
  ++history_count;

  uint16_t best_period = 0;
  for (uint32_t p = 1; p <= 64; ++p) {
    if (history_count < 4 * p) continue;
    uint32_t mismatches = 0;
    for (uint32_t i = 0; i < p; ++i) {
      const uint8_t newest = history_back(i);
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

bool rotation_ready() {
  return rotation_period != 0 && rotation_confidence >= 3;
}

uint8_t predicted_set(uint32_t offset) {
  const uint32_t p = rotation_period;
  const uint32_t start = history_count - p;
  const uint32_t position = (start + ((offset - 1) % p)) & (HISTORY_SIZE - 1);
  return set_history[position];
}

bool rotation_visit_near(uint8_t target_set, uint32_t deadline) {
  if (!rotation_ready()) return false;
  const uint32_t p = rotation_period;
  const uint32_t tolerance = std::max<uint32_t>(2, p / 8);
  uint32_t best = 0xffffffffu;
  for (uint32_t offset = 1; offset <= p; ++offset) {
    if (predicted_set(offset) != target_set) continue;
    const uint32_t base = offset;
    uint32_t k = 0;
    if (deadline > base) k = (deadline - base + p / 2) / p;
    for (uint32_t trial = k; trial <= k + 1; ++trial) {
      const uint32_t visit = base + trial * p;
      const uint32_t distance = visit > deadline ? visit - deadline : deadline - visit;
      if (distance < best) best = distance;
    }
  }
  return best <= tolerance;
}

bool rotation_visit_in_window(uint8_t target_set, uint32_t low,
                              uint32_t high) {
  if (!rotation_ready()) return false;
  const uint32_t p = rotation_period;
  const uint32_t limit = std::min<uint32_t>(p, high);
  for (uint32_t offset = 1; offset <= limit; ++offset) {
    if (offset >= low && predicted_set(offset) == target_set) return true;
  }
  return false;
}

bool process_calendar(uint32_t now, int &accepted_this_call) {
  const uint32_t bucket = now & (CAL_SIZE - 1);
  int16_t current = calendar[bucket];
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

    const uint32_t deadline = e.last + static_cast<uint32_t>(e.interval);
    const uint32_t remaining = deadline - now;
    const bool before_deadline = remaining != 0 && remaining < 0x80000000u;
    const bool eligible = before_deadline && e.confidence >= 2 &&
        !(e.flags & (RESIDENT | PENDING));
    if (eligible) {
      recurrence_candidate = true;
      const bool rotation_allows = !rotation_ready() ||
          rotation_visit_near(static_cast<uint8_t>(e.line & 63u), remaining);
      if (rotation_allows && accepted_this_call < 2) {
        if (prefetch_line(e.line << 6, 1) != 0) {
          e.flags |= PENDING;
          ++accepted_this_call;
        }
      }
    }

    const uint32_t delay = std::max<uint32_t>(1,
        static_cast<uint32_t>(e.interval) - recurrence_lead(e.interval));
    schedule_at(index, now + delay);
    if (!before_deadline && e.confidence > 0) --e.confidence;
    current = next;
  }
  return recurrence_candidate;
}

bool recently_issued(uint64_t line, uint32_t now) {
  RecentRequest &r = recent_requests[mix32(line) & (RECENT_SIZE - 1)];
  return r.valid && r.line == line && (now - r.last_issue) < 24;
}

void note_issued(uint64_t line, uint32_t now) {
  RecentRequest &r = recent_requests[mix32(line) & (RECENT_SIZE - 1)];
  r.line = line;
  r.last_issue = now;
  r.valid = 1;
}

bool operate_stride(uint64_t line, uint64_t ip, uint32_t now,
                    bool recurrence_candidate, int &accepted_this_call) {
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
      const bool can_generate = rotation_ready() || !recurrence_candidate;
      if (can_generate && e.confidence >= 2 && accepted_this_call < 2) {
        const int64_t target = static_cast<int64_t>(line) +
                               static_cast<int64_t>(stride) * 2;
        if (target >= 0 && target < (int64_t(1) << 58)) {
          const uint64_t target_line = static_cast<uint64_t>(target);
          const bool same_page = (target_line >> 6) == (line >> 6);
          const uint8_t target_set = static_cast<uint8_t>(target_line & 63u);
          const bool rotation_allows = !rotation_ready() ||
              rotation_visit_in_window(target_set, 3, 32);
          if (same_page && rotation_allows && !recently_issued(target_line, now)) {
            if (prefetch_line(target_line << 6, 1) != 0) {
              note_issued(target_line, now);
              ++accepted_this_call;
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
} // namespace

void pf_init() {
  memset(rec_table, 0, sizeof(rec_table));
  memset(stride_table, 0, sizeof(stride_table));
  memset(recent_requests, 0, sizeof(recent_requests));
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
  const bool recurrence_candidate = process_calendar(demand_ordinal,
                                                       accepted_this_call);
  operate_stride(line, ip, demand_ordinal, recurrence_candidate,
                 accepted_this_call);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const uint32_t index = rec_index(line);
  if ((rec_table[index].flags & VALID) && rec_table[index].line == line) {
    rec_table[index].flags |= RESIDENT;
    rec_table[index].flags &= static_cast<uint8_t>(~PENDING);
  }
  (void)prefetch;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const uint32_t evicted_index = rec_index(evicted_line);
    if ((rec_table[evicted_index].flags & VALID) &&
        rec_table[evicted_index].line == evicted_line)
      rec_table[evicted_index].flags &= static_cast<uint8_t>(~(RESIDENT | PENDING));
  }
}