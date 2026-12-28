#include "pf_api.h"

#define PREFETCH_SAFETY_EVENTS 16

namespace {
constexpr uint32_t SETS = 128;
constexpr uint32_t WAYS = 4;
constexpr uint32_t ENTRIES = SETS * WAYS;
constexpr uint32_t WHEEL_SIZE = 4096;
constexpr uint16_t NONE = 0xffff;
constexpr uint8_t STATE_NONE = 0;
constexpr uint8_t STATE_OUTSTANDING = 1;
constexpr uint8_t STATE_FILLED = 2;

struct Entry {
  uint64_t line;
  uint32_t last_event;
  uint32_t issue_event;
  uint32_t due_event;
  uint32_t scheduled_event;
  uint32_t interval;
  uint16_t next;
  uint16_t prev;
  uint16_t bucket;
  uint8_t confidence;
  uint8_t state;
  uint8_t valid;
};

Entry entries[ENTRIES];
uint16_t wheel[WHEEL_SIZE];
uint32_t event_count;
uint32_t fill_delay_events;

uint32_t set_for(uint64_t line) {
  uint64_t x = line;
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x) & (SETS - 1);
}

int find_entry(uint64_t line) {
  const uint32_t base = set_for(line) * WAYS;
  for (uint32_t i = 0; i < WAYS; ++i) {
    const uint32_t idx = base + i;
    if (entries[idx].valid && entries[idx].line == line)
      return static_cast<int>(idx);
  }
  return -1;
}

void unlink_schedule(uint16_t idx) {
  Entry &e = entries[idx];
  if (e.bucket == NONE)
    return;
  if (e.prev != NONE)
    entries[e.prev].next = e.next;
  else
    wheel[e.bucket] = e.next;
  if (e.next != NONE)
    entries[e.next].prev = e.prev;
  e.next = NONE;
  e.prev = NONE;
  e.bucket = NONE;
}

void link_schedule(uint16_t idx, uint32_t when) {
  Entry &e = entries[idx];
  unlink_schedule(idx);
  e.scheduled_event = when;
  e.bucket = static_cast<uint16_t>(when & (WHEEL_SIZE - 1));
  e.prev = NONE;
  e.next = wheel[e.bucket];
  if (e.next != NONE)
    entries[e.next].prev = idx;
  wheel[e.bucket] = idx;
}

int allocate_entry(uint64_t line) {
  const uint32_t base = set_for(line) * WAYS;
  uint32_t victim = base;
  uint32_t greatest_age = 0;
  for (uint32_t i = 0; i < WAYS; ++i) {
    const uint32_t idx = base + i;
    if (!entries[idx].valid) {
      victim = idx;
      greatest_age = 0xffffffffu;
      break;
    }
    const uint32_t age = event_count - entries[idx].last_event;
    if (age >= greatest_age) {
      greatest_age = age;
      victim = idx;
    }
  }
  Entry &e = entries[victim];
  unlink_schedule(static_cast<uint16_t>(victim));
  e = Entry{};
  e.line = line;
  e.last_event = event_count;
  e.next = NONE;
  e.prev = NONE;
  e.bucket = NONE;
  e.valid = 1;
  return static_cast<int>(victim);
}

void reduce_confidence(Entry &e) {
  if (e.confidence > 0)
    --e.confidence;
}

void schedule_next(uint16_t idx) {
  Entry &e = entries[idx];
  unlink_schedule(idx);
  if (!e.valid || e.confidence < 3 || e.interval == 0)
    return;

  const uint32_t lead = fill_delay_events + PREFETCH_SAFETY_EVENTS;
  if (e.interval <= lead + 2)
    return;

  e.due_event = e.last_event + e.interval;
  const uint32_t issue_event = e.due_event - lead;
  const uint32_t until_issue = issue_event - event_count;
  if (until_issue == 0 || until_issue > 0x7fffffffu)
    return;
  link_schedule(idx, issue_event);
}

void observe_interval(Entry &e, uint32_t delta) {
  if (delta == 0 || delta > (1u << 24))
    return;
  if (e.interval == 0) {
    e.interval = delta;
    e.confidence = 1;
    return;
  }

  const uint32_t estimate = e.interval;
  const uint32_t error = delta > estimate ? delta - estimate : estimate - delta;
  const uint32_t tolerance = std::max<uint32_t>(8, estimate / 5);
  if (error <= tolerance) {
    e.interval = (estimate * 3u + delta) / 4u;
    if (e.confidence < 7)
      ++e.confidence;
  } else {
    reduce_confidence(e);
    if (e.confidence <= 1) {
      e.interval = delta;
      e.confidence = 1;
    }
  }
}

void process_current_bucket() {
  const uint16_t bucket = static_cast<uint16_t>(event_count & (WHEEL_SIZE - 1));
  uint16_t idx = wheel[bucket];
  while (idx != NONE) {
    const uint16_t next = entries[idx].next;
    Entry &e = entries[idx];
    unlink_schedule(idx);

    if (!e.valid || e.confidence < 3) {
      idx = next;
      continue;
    }

    const uint32_t until_scheduled = e.scheduled_event - event_count;
    if (until_scheduled != 0 && until_scheduled < 0x80000000u) {
      link_schedule(idx, e.scheduled_event);
      idx = next;
      continue;
    }

    const uint32_t remaining = e.due_event - event_count;
    const uint32_t lead = fill_delay_events + PREFETCH_SAFETY_EVENTS;
    if (remaining == 0 || remaining >= 0x80000000u) {
      idx = next;
      continue;
    }
    if (remaining > lead + 2) {
      link_schedule(idx, e.due_event - lead);
      idx = next;
      continue;
    }

    if (e.state == STATE_OUTSTANDING) {
      const uint32_t age = event_count - e.issue_event;
      if (age <= fill_delay_events * 3u + 32u) {
        idx = next;
        continue;
      }
      e.state = STATE_NONE;
    }

    if (prefetch_line(e.line << 6, 1) != 0) {
      e.state = STATE_OUTSTANDING;
      e.issue_event = event_count;
    } else {
      const uint32_t retry = event_count + 8;
      const uint32_t retry_remaining = e.due_event - retry;
      if (retry_remaining != 0 && retry_remaining < 0x80000000u)
        link_schedule(idx, retry);
    }
    idx = next;
  }
}
} // namespace

void pf_init() {
  memset(entries, 0, sizeof(entries));
  for (uint32_t i = 0; i < WHEEL_SIZE; ++i)
    wheel[i] = NONE;
  for (uint32_t i = 0; i < ENTRIES; ++i) {
    entries[i].next = NONE;
    entries[i].prev = NONE;
    entries[i].bucket = NONE;
  }
  event_count = 0;
  fill_delay_events = 64;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;

  ++event_count;
  process_current_bucket();

  const uint64_t line = addr >> 6;
  int found = find_entry(line);
  if (found < 0)
    found = allocate_entry(line);
  Entry &e = entries[found];

  if (e.state == STATE_FILLED) {
    if (useful_prefetch) {
      if (e.confidence < 7)
        ++e.confidence;
    } else {
      reduce_confidence(e);
    }
    e.state = STATE_NONE;
  } else if (e.state == STATE_OUTSTANDING) {
    e.state = STATE_NONE;
  }

  const uint32_t delta = event_count - e.last_event;
  if (delta != 0)
    observe_interval(e, delta);
  e.last_event = event_count;
  schedule_next(static_cast<uint16_t>(found));
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const int found = find_entry(line);
  if (prefetch && found >= 0) {
    Entry &e = entries[found];
    if (e.state == STATE_OUTSTANDING) {
      uint32_t delay = event_count - e.issue_event;
      if (delay == 0)
        delay = 1;
      if (delay < (1u << 20))
        fill_delay_events = (fill_delay_events * 7u + delay) / 8u;
      e.state = STATE_FILLED;
    }
  }

  if (evicted_addr != 0) {
    const int evicted = find_entry(evicted_addr >> 6);
    if (evicted >= 0 && entries[evicted].state == STATE_FILLED) {
      reduce_confidence(entries[evicted]);
      entries[evicted].state = STATE_NONE;
    }
  }
}