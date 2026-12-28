#include "pf_api.h"

namespace {
constexpr uint32_t TABLE_SETS = 128;
constexpr uint32_t WAYS = 4;
constexpr uint32_t TABLE_SIZE = TABLE_SETS * WAYS;
constexpr uint32_t WHEEL_SIZE = 256;
static const uint32_t STABILITY_DIVISOR = 5;

struct Entry {
  uint64_t tag;
  uint64_t last_evict;
  uint64_t issue_tick;
  uint64_t due;
  uint32_t mean_interval;
  uint32_t deviation;
  uint32_t last_touch;
  int16_t sched_next;
  uint8_t valid;
  uint8_t evicted;
  uint8_t scheduled;
  uint8_t issue_active;
  uint8_t await_use;
  uint8_t l2_pending;
  uint8_t refaults;
  uint8_t trials;
  uint8_t successes;
  uint8_t failures;
};

Entry table[TABLE_SIZE];
int16_t wheel[WHEEL_SIZE];
uint64_t load_tick = 0;
uint32_t touch_clock = 0;
uint32_t fill_lag = 8;
uint32_t use_lag = 0;
int requests_this_call = 0;

static_assert(sizeof(table) + sizeof(wheel) <= 32 * 1024,
              "prefetcher metadata exceeds 32 KiB");

uint32_t set_for(uint64_t line) {
  uint64_t mixed = line ^ (line >> 17) ^ (line >> 31) ^ (line >> 43);
  return static_cast<uint32_t>(mixed) & (TABLE_SETS - 1);
}

void unschedule(int index) {
  Entry &e = table[index];
  if (!e.scheduled) return;
  uint32_t slot = static_cast<uint32_t>(e.due) & (WHEEL_SIZE - 1);
  int16_t *link = &wheel[slot];
  while (*link != -1) {
    if (*link == index) {
      *link = table[*link].sched_next;
      break;
    }
    link = &table[*link].sched_next;
  }
  e.scheduled = 0;
  e.sched_next = -1;
}

void schedule_at(int index, uint64_t due) {
  Entry &e = table[index];
  if (e.scheduled) unschedule(index);
  e.due = due;
  e.scheduled = 1;
  uint32_t slot = static_cast<uint32_t>(due) & (WHEEL_SIZE - 1);
  e.sched_next = wheel[slot];
  wheel[slot] = static_cast<int16_t>(index);
}

int find_entry(uint64_t line) {
  uint32_t base = set_for(line) * WAYS;
  for (uint32_t w = 0; w < WAYS; ++w) {
    int i = static_cast<int>(base + w);
    if (table[i].valid && table[i].tag == line) return i;
  }
  return -1;
}

int get_entry(uint64_t line) {
  int found = find_entry(line);
  if (found >= 0) {
    table[found].last_touch = ++touch_clock;
    return found;
  }

  uint32_t base = set_for(line) * WAYS;
  int victim = static_cast<int>(base);
  for (uint32_t w = 0; w < WAYS; ++w) {
    int i = static_cast<int>(base + w);
    if (!table[i].valid) {
      victim = i;
      break;
    }
    if ((table[i].scheduled || table[i].issue_active || table[i].await_use ||
         table[i].l2_pending) == 0 &&
        table[i].last_touch < table[victim].last_touch)
      victim = i;
  }

  if (table[victim].valid) unschedule(victim);
  Entry &e = table[victim];
  memset(&e, 0, sizeof(e));
  e.valid = 1;
  e.tag = line;
  e.last_touch = ++touch_clock;
  e.sched_next = -1;
  return victim;
}

uint32_t bounded_interval(uint64_t value) {
  if (value == 0) return 1;
  if (value > 1000000) return 1000000;
  return static_cast<uint32_t>(value);
}

void update_ewma(uint32_t &estimate, uint32_t sample) {
  if (estimate == 0) estimate = sample;
  else estimate = (7 * estimate + sample + 4) / 8;
}

bool stable(const Entry &e) {
  if (e.refaults < 3 || e.mean_interval == 0) return false;
  uint32_t limit = std::max<uint32_t>(2, e.mean_interval / STABILITY_DIVISOR);
  return e.deviation <= limit;
}

bool allow_prediction(const Entry &e) {
  if (!stable(e)) return false;
  if (e.trials >= 2 && e.successes == 0) return false;
  if (e.failures > e.successes + 1) return false;
  return true;
}

uint32_t prediction_lead() {
  uint32_t lead = std::max<uint32_t>(1, fill_lag);
  uint32_t margin = 2;
  if (use_lag != 0 && use_lag > fill_lag * 2) margin = 0;
  else if (use_lag != 0 && use_lag < fill_lag)
    margin = std::max<uint32_t>(2, fill_lag / 4);
  return std::min<uint32_t>(128, lead + margin);
}

void schedule_prediction(int index) {
  Entry &e = table[index];
  if (!e.valid || !e.evicted || e.scheduled || e.issue_active ||
      e.await_use || e.l2_pending || !allow_prediction(e))
    return;

  uint64_t expected = e.last_evict + e.mean_interval;
  uint32_t lead = prediction_lead();
  uint64_t due = expected > lead ? expected - lead : load_tick + 1;
  if (due <= load_tick) due = load_tick + 1;
  schedule_at(index, due);
}

void note_failure(Entry &e) {
  if (e.failures < 15) ++e.failures;
}

void note_success(Entry &e) {
  if (e.successes < 15) ++e.successes;
}

void record_eviction(uint64_t line) {
  int index = get_entry(line);
  Entry &e = table[index];
  if (e.await_use) {
    note_failure(e);
    e.await_use = 0;
  }
  if (e.scheduled) unschedule(index);
  e.evicted = 1;
  e.last_evict = load_tick;
  schedule_prediction(index);
}

void record_refault(Entry &e) {
  uint32_t interval = bounded_interval(load_tick - e.last_evict);
  uint32_t previous_mean = e.mean_interval;

  if (e.l2_pending) {
    uint32_t tolerance = std::max<uint32_t>(2, std::max(e.deviation * 2,
                                                        previous_mean / 4));
    uint32_t delta = interval > previous_mean ? interval - previous_mean
                                              : previous_mean - interval;
    if (previous_mean != 0 && delta <= tolerance) note_success(e);
    else note_failure(e);
    update_ewma(use_lag, bounded_interval(load_tick - e.issue_tick));
    e.l2_pending = 0;
  }

  if (e.mean_interval == 0) {
    e.mean_interval = interval;
    e.deviation = 0;
  } else {
    uint32_t delta = interval > e.mean_interval ? interval - e.mean_interval
                                                : e.mean_interval - interval;
    e.mean_interval = (3 * e.mean_interval + interval + 2) / 4;
    e.deviation = (3 * e.deviation + delta + 2) / 4;
  }
  if (e.refaults < 15) ++e.refaults;
  e.evicted = 0;
}

void try_issue(int index) {
  Entry &e = table[index];
  if (!e.valid || !e.evicted || !allow_prediction(e)) return;
  if (e.issue_active || e.await_use || e.l2_pending) return;
  if (requests_this_call >= 8) {
    schedule_at(index, load_tick + 1);
    return;
  }

  bool high_confidence = e.refaults >= 5 && e.successes > 0 &&
      e.deviation <= std::max<uint32_t>(2, e.mean_interval /
                                           (2 * STABILITY_DIVISOR));
  bool fill_l1 = high_confidence && e.mean_interval <= 512;
  int accepted = prefetch_line(e.tag << 6, fill_l1 ? 1 : 0);
  ++requests_this_call;
  if (!accepted) {
    schedule_at(index, load_tick + 1);
    return;
  }

  if (e.trials < 15) ++e.trials;
  e.issue_tick = load_tick;
  if (fill_l1) {
    e.issue_active = 1;
    e.await_use = 1;
  } else {
    e.l2_pending = 1;
  }
}

void process_due(uint64_t current_line) {
  uint32_t slot = static_cast<uint32_t>(load_tick) & (WHEEL_SIZE - 1);
  int16_t *link = &wheel[slot];
  while (*link != -1) {
    int index = *link;
    Entry &e = table[index];
    if (!e.valid || !e.scheduled) {
      *link = e.sched_next;
      e.scheduled = 0;
      e.sched_next = -1;
      continue;
    }
    if (e.due > load_tick) {
      link = &e.sched_next;
      continue;
    }

    *link = e.sched_next;
    e.scheduled = 0;
    e.sched_next = -1;
    if (e.tag == current_line) continue;
    try_issue(index);
  }
}

void note_fill_lag(Entry &e) {
  update_ewma(fill_lag, bounded_interval(load_tick - e.issue_tick));
  fill_lag = std::max<uint32_t>(1, std::min<uint32_t>(128, fill_lag));
  e.issue_active = 0;
}
} // namespace

void pf_init() {
  memset(table, 0, sizeof(table));
  for (uint32_t i = 0; i < WHEEL_SIZE; ++i) wheel[i] = -1;
  load_tick = 0;
  touch_clock = 0;
  fill_lag = 8;
  use_lag = 0;
  requests_this_call = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch,
                int type) {
  (void)ip;
  (void)type;
  ++load_tick;
  requests_this_call = 0;
  uint64_t line = addr >> 6;
  process_due(line);

  int index = get_entry(line);
  Entry &e = table[index];

  if (useful_prefetch && e.await_use) {
    note_success(e);
    update_ewma(use_lag, bounded_interval(load_tick - e.issue_tick));
    e.await_use = 0;
  } else if (e.await_use) {
    note_failure(e);
    e.await_use = 0;
  }

  if (e.evicted) {
    if (e.scheduled) unschedule(index);
    record_refault(e);
  }

  if (cache_hit && e.evicted) {
    e.evicted = 0;
    if (e.scheduled) unschedule(index);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) record_eviction(evicted_addr >> 6);

  uint64_t line = addr >> 6;
  int index = get_entry(line);
  Entry &e = table[index];
  if (e.scheduled) unschedule(index);
  e.evicted = 0;
  if (prefetch && e.issue_active) note_fill_lag(e);
}