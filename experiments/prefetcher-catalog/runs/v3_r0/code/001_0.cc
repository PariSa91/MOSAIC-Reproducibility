#include "pf_api.h"

namespace {
// 768 entries * 40 bytes, plus the wheel and small globals, fit within 32 KiB.
constexpr int SETS = 128;
constexpr int WAYS = 6;
constexpr int ENTRIES = SETS * WAYS;
constexpr int WHEEL_SIZE = 256;
constexpr uint64_t MAX_INTERVAL = 1ull << 20;

enum : uint8_t {
  VALID       = 1u << 0,
  RESIDENT    = 1u << 1,
  IN_FLIGHT   = 1u << 2,
  SCHEDULED   = 1u << 3,
  WAIT_EVICT  = 1u << 4
};

struct Entry {
  uint64_t tag;
  uint64_t last_event;
  uint64_t predicted_event;
  uint32_t interval;
  uint32_t previous_interval;
  int16_t next;
  int16_t prev;
  uint16_t bucket;
  uint8_t confidence;
  uint8_t flags;
};

Entry entries[ENTRIES];
int16_t wheel_heads[WHEEL_SIZE];
uint64_t load_event = 0;
int lead_events = 12;

int find_entry(uint64_t line) {
  const int base = static_cast<int>(line % SETS) * WAYS;
  for (int w = 0; w < WAYS; ++w) {
    const int i = base + w;
    if ((entries[i].flags & VALID) && entries[i].tag == line)
      return i;
  }
  return -1;
}

void unlink_schedule(int i) {
  Entry &e = entries[i];
  if (!(e.flags & SCHEDULED))
    return;
  const int b = e.bucket;
  if (e.prev >= 0)
    entries[e.prev].next = e.next;
  else
    wheel_heads[b] = e.next;
  if (e.next >= 0)
    entries[e.next].prev = e.prev;
  e.next = -1;
  e.prev = -1;
  e.flags &= static_cast<uint8_t>(~SCHEDULED);
}

void schedule_entry(int i, uint64_t due) {
  Entry &e = entries[i];
  unlink_schedule(i);
  if (due <= load_event)
    due = load_event + 1;
  const uint16_t b = static_cast<uint16_t>(due % WHEEL_SIZE);
  e.bucket = b;
  e.prev = -1;
  e.next = wheel_heads[b];
  if (e.next >= 0)
    entries[e.next].prev = static_cast<int16_t>(i);
  wheel_heads[b] = static_cast<int16_t>(i);
  e.flags |= SCHEDULED;
}

int allocate_entry(uint64_t line) {
  const int base = static_cast<int>(line % SETS) * WAYS;
  int victim = base;
  for (int w = 0; w < WAYS; ++w) {
    const int i = base + w;
    if (!(entries[i].flags & VALID))
      return i;
    if (entries[i].last_event < entries[victim].last_event)
      victim = i;
  }
  unlink_schedule(victim);
  return victim;
}

void process_due_entries() {
  const uint16_t b = static_cast<uint16_t>(load_event % WHEEL_SIZE);
  int i = wheel_heads[b];
  while (i >= 0) {
    const int next = entries[i].next;
    Entry &e = entries[i];
    if ((e.flags & SCHEDULED) && e.bucket == b && e.predicted_event != 0) {
      // The wheel can contain entries with a later due time in this same bucket.
      // Their exact due time is stored separately as predicted_event minus lead;
      // schedule_entry's due value is represented by a per-entry field below.
    }
    i = next;
  }
}

// A separate due time is needed because the predicted recurrence time is retained
// while a request waits for eviction.
uint64_t due_times[ENTRIES];

void process_due_entries_real() {
  const uint16_t b = static_cast<uint16_t>(load_event % WHEEL_SIZE);
  int i = wheel_heads[b];
  while (i >= 0) {
    const int next = entries[i].next;
    Entry &e = entries[i];
    if ((e.flags & SCHEDULED) && due_times[i] <= load_event) {
      unlink_schedule(i);
      if (!(e.flags & VALID) || e.confidence < 2 || e.interval == 0) {
        e.flags &= static_cast<uint8_t>(~WAIT_EVICT);
      } else if (e.flags & RESIDENT) {
        e.flags |= WAIT_EVICT;
      } else if (!(e.flags & IN_FLIGHT)) {
        const int accepted = prefetch_line(e.tag << 6, 1);
        if (accepted) {
          e.flags |= IN_FLIGHT;
          e.flags &= static_cast<uint8_t>(~WAIT_EVICT);
        } else {
          schedule_entry(i, load_event + 4);
        }
      }
    }
    i = next;
  }
}

void arm_next_recurrence(int i) {
  Entry &e = entries[i];
  if (e.confidence < 2 || e.interval == 0) {
    unlink_schedule(i);
    e.flags &= static_cast<uint8_t>(~WAIT_EVICT);
    return;
  }
  uint64_t local_lead = static_cast<uint64_t>(lead_events);
  local_lead = std::min<uint64_t>(local_lead,
      std::max<uint64_t>(1, static_cast<uint64_t>(e.interval) / 3));
  const uint64_t due = e.predicted_event > local_lead
                           ? e.predicted_event - local_lead
                           : load_event + 1;
  e.flags &= static_cast<uint8_t>(~WAIT_EVICT);
  schedule_entry(i, due);
}

void tune_lead_on_use(uint64_t age) {
  if (age <= 1) {
    if (lead_events < 96)
      ++lead_events;
  } else if (age > static_cast<uint64_t>(std::max(16, lead_events * 2))) {
    if (lead_events > 3)
      --lead_events;
  }
}
}

void pf_init() {
  std::memset(entries, 0, sizeof(entries));
  std::memset(due_times, 0, sizeof(due_times));
  for (int i = 0; i < ENTRIES; ++i) {
    entries[i].next = -1;
    entries[i].prev = -1;
  }
  for (int i = 0; i < WHEEL_SIZE; ++i)
    wheel_heads[i] = -1;
  load_event = 0;
  lead_events = 12;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_event;
  process_due_entries_real();

  const uint64_t line = addr >> 6;
  int i = find_entry(line);
  if (i < 0) {
    i = allocate_entry(line);
    Entry &fresh = entries[i];
    fresh = Entry{};
    fresh.tag = line;
    fresh.last_event = load_event;
    fresh.next = -1;
    fresh.prev = -1;
    fresh.flags = VALID;
    if (cache_hit)
      fresh.flags |= RESIDENT;
    return;
  }

  Entry &e = entries[i];
  if (useful_prefetch) {
    const uint64_t age = load_event >= due_times[i]
                             ? load_event - due_times[i] : 0;
    tune_lead_on_use(age);
  }
  if ((e.flags & IN_FLIGHT) && !cache_hit) {
    if (lead_events < 96)
      lead_events = std::min(96, lead_events + 2);
  }

  if (cache_hit)
    e.flags |= RESIDENT;
  else
    e.flags &= static_cast<uint8_t>(~RESIDENT);
  e.flags &= static_cast<uint8_t>(~WAIT_EVICT);

  const uint64_t delta64 = load_event - e.last_event;
  if (delta64 != 0 && delta64 <= MAX_INTERVAL) {
    const uint32_t delta = static_cast<uint32_t>(delta64);
    if (e.interval == 0) {
      e.interval = delta;
      e.previous_interval = delta;
      e.confidence = 1;
    } else {
      const uint32_t tolerance = std::max<uint32_t>(3, e.previous_interval / 5);
      const uint32_t difference = delta > e.previous_interval
                                      ? delta - e.previous_interval
                                      : e.previous_interval - delta;
      if (difference <= tolerance) {
        if (e.confidence < 7)
          ++e.confidence;
        // A weighted update responds more quickly to changing recurrence rates.
        e.interval = static_cast<uint32_t>((e.interval + 2ull * delta) / 3ull);
      } else {
        e.confidence = 1;
        e.interval = static_cast<uint32_t>((e.interval + delta) / 2ull);
      }
      e.previous_interval = delta;
    }
  } else if (delta64 > MAX_INTERVAL) {
    e.interval = 0;
    e.previous_interval = 0;
    e.confidence = 0;
  }

  e.last_event = load_event;
  e.predicted_event = load_event + e.interval;
  arm_next_recurrence(i);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    const int old = find_entry(evicted_addr >> 6);
    if (old >= 0) {
      Entry &e = entries[old];
      e.flags &= static_cast<uint8_t>(~RESIDENT);
      if ((e.flags & WAIT_EVICT) && e.confidence >= 2 && e.interval != 0) {
        const uint64_t grace = std::max<uint64_t>(8, e.interval / 4);
        if (load_event <= e.predicted_event + grace)
          schedule_entry(old, load_event + 1);
        else
          e.flags &= static_cast<uint8_t>(~WAIT_EVICT);
      }
    }
  }

  const int i = find_entry(addr >> 6);
  if (i >= 0) {
    Entry &e = entries[i];
    e.flags &= static_cast<uint8_t>(~IN_FLIGHT);
    e.flags |= RESIDENT;
    if (prefetch)
      due_times[i] = load_event;
  }
}