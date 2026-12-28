#include "pf_api.h"

namespace {
constexpr int ENTRY_COUNT = 768;
constexpr int SET_COUNT = 192;
constexpr int WAYS = 4;
constexpr int WHEEL_SIZE = 256;
constexpr uint32_t MAX_INTERVAL = 1u << 20;

enum : uint8_t {
  VALID = 1,
  RESIDENT = 2,
  IN_FLIGHT = 4,
  SCHEDULED = 8
};

struct Entry {
  uint64_t tag;
  uint32_t last_event;
  uint32_t due_event;
  uint32_t fill_event;
  uint32_t interval;
  uint32_t previous_interval;
  uint32_t attempted_target;
  int16_t next;
  uint16_t bucket;
  uint8_t confidence;
  uint8_t flags;
  uint8_t lead;
};

Entry entries[ENTRY_COUNT];
int16_t wheel_heads[WHEEL_SIZE];
uint32_t load_event = 0;

uint32_t set_hash(uint64_t line) {
  line ^= line >> 17;
  line *= 0x9e3779b97f4a7c15ull;
  line ^= line >> 29;
  return static_cast<uint32_t>(line % SET_COUNT);
}

int find_entry(uint64_t line) {
  const int base = static_cast<int>(set_hash(line)) * WAYS;
  for (int w = 0; w < WAYS; ++w) {
    const int i = base + w;
    if ((entries[i].flags & VALID) && entries[i].tag == line)
      return i;
  }
  return -1;
}

bool due_now(uint32_t due) {
  return static_cast<int32_t>(due - load_event) <= 0;
}

void unlink_schedule(int i) {
  Entry &e = entries[i];
  if (!(e.flags & SCHEDULED))
    return;

  const int b = e.bucket;
  int16_t prev = -1;
  int16_t cur = wheel_heads[b];
  while (cur >= 0) {
    if (cur == i) {
      if (prev < 0)
        wheel_heads[b] = entries[cur].next;
      else
        entries[prev].next = entries[cur].next;
      break;
    }
    prev = cur;
    cur = entries[cur].next;
  }
  e.next = -1;
  e.flags &= static_cast<uint8_t>(~SCHEDULED);
}

void schedule_at(int i, uint32_t due) {
  Entry &e = entries[i];
  unlink_schedule(i);
  if (static_cast<int32_t>(due - load_event) <= 0)
    due = load_event + 1;
  const uint16_t b = static_cast<uint16_t>(due % WHEEL_SIZE);
  e.due_event = due;
  e.bucket = b;
  e.next = wheel_heads[b];
  wheel_heads[b] = static_cast<int16_t>(i);
  e.flags |= SCHEDULED;
}

void schedule_next_recurrence(int i) {
  Entry &e = entries[i];
  if (!(e.flags & VALID) || e.confidence < 3 || e.interval == 0 ||
      (e.flags & IN_FLIGHT)) {
    unlink_schedule(i);
    return;
  }

  const uint32_t target = e.last_event + e.interval;
  if (target == e.attempted_target) {
    unlink_schedule(i);
    return;
  }

  uint32_t lead = e.lead;
  const uint32_t max_lead = std::max<uint32_t>(1, e.interval / 3);
  if (lead > max_lead)
    lead = max_lead;
  uint32_t due = target - lead;
  if (static_cast<int32_t>(due - load_event) <= 0)
    due = load_event + 1;
  schedule_at(i, due);
}

int allocate_entry(uint64_t line) {
  const int base = static_cast<int>(set_hash(line)) * WAYS;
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
  int16_t cur = wheel_heads[b];
  int16_t prev = -1;
  while (cur >= 0) {
    const int i = cur;
    Entry &e = entries[i];
    const int16_t next = e.next;
    if (due_now(e.due_event)) {
      if (prev < 0)
        wheel_heads[b] = next;
      else
        entries[prev].next = next;
      e.next = -1;
      e.flags &= static_cast<uint8_t>(~SCHEDULED);

      if ((e.flags & VALID) && e.confidence >= 3 && e.interval != 0) {
        if (e.flags & RESIDENT) {
          // Keep this recurrence from being retried on every later eviction.
          e.attempted_target = e.last_event + e.interval;
        } else if (!(e.flags & IN_FLIGHT)) {
          if (prefetch_line(e.tag << 6, 1)) {
            e.flags |= IN_FLIGHT;
            e.attempted_target = e.last_event + e.interval;
          } else {
            schedule_at(i, load_event + 4);
          }
        }
      }
    } else {
      prev = cur;
    }
    cur = next;
  }
}

void update_interval(Entry &e, uint32_t delta) {
  if (delta == 0 || delta > MAX_INTERVAL) {
    e.interval = 0;
    e.previous_interval = 0;
    e.confidence = 0;
    unlink_schedule(static_cast<int>(&e - entries));
    return;
  }

  if (e.interval == 0) {
    e.interval = delta;
    e.previous_interval = delta;
    e.confidence = 1;
    return;
  }

  const uint32_t reference = e.previous_interval ? e.previous_interval : e.interval;
  const uint32_t tolerance = std::max<uint32_t>(2, reference / 4);
  const uint32_t difference = delta > reference ? delta - reference : reference - delta;
  if (difference <= tolerance) {
    if (e.confidence < 7)
      ++e.confidence;
    e.interval = static_cast<uint32_t>((3ull * e.interval + delta) / 4ull);
  } else {
    e.confidence = 1;
    e.interval = static_cast<uint32_t>((static_cast<uint64_t>(e.interval) + delta) / 2ull);
  }
  e.previous_interval = delta;
}

void tune_lead(Entry &e, uint32_t age) {
  if (age <= 2) {
    if (e.lead < 128)
      e.lead = static_cast<uint8_t>(std::min<int>(128, e.lead + 2));
  } else if (age > std::max<uint32_t>(8, static_cast<uint32_t>(e.lead) * 2)) {
    if (e.lead > 2)
      --e.lead;
  }
}
}

void pf_init() {
  std::memset(entries, 0, sizeof(entries));
  for (int i = 0; i < ENTRY_COUNT; ++i)
    entries[i].next = -1;
  for (int i = 0; i < WHEEL_SIZE; ++i)
    wheel_heads[i] = -1;
  load_event = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_event;
  process_due_entries();

  const uint64_t line = addr >> 6;
  int i = find_entry(line);
  if (i < 0) {
    i = allocate_entry(line);
    Entry &e = entries[i];
    e = Entry{};
    e.tag = line;
    e.last_event = load_event;
    e.next = -1;
    e.flags = VALID;
    e.lead = 16;
    if (cache_hit)
      e.flags |= RESIDENT;
    return;
  }

  Entry &e = entries[i];
  if (useful_prefetch && e.fill_event != 0)
    tune_lead(e, load_event - e.fill_event);

  if ((e.flags & IN_FLIGHT) && !cache_hit) {
    e.lead = static_cast<uint8_t>(std::min<int>(128, e.lead + 4));
  }

  if (cache_hit)
    e.flags |= RESIDENT;
  else
    e.flags &= static_cast<uint8_t>(~RESIDENT);

  const uint32_t delta = load_event - e.last_event;
  update_interval(e, delta);
  e.last_event = load_event;

  if (e.confidence >= 3 && e.interval != 0)
    schedule_next_recurrence(i);
  else
    unlink_schedule(i);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0) {
    const int old = find_entry(evicted_addr >> 6);
    if (old >= 0) {
      Entry &e = entries[old];
      e.flags &= static_cast<uint8_t>(~(RESIDENT | IN_FLIGHT));
      schedule_next_recurrence(old);
    }
  }

  const int i = find_entry(addr >> 6);
  if (i >= 0) {
    Entry &e = entries[i];
    e.flags &= static_cast<uint8_t>(~IN_FLIGHT);
    e.flags |= RESIDENT;
    if (prefetch)
      e.fill_event = load_event;
    else
      e.fill_event = 0;
  }
}