#include "pf_api.h"

namespace {
static const int MAX_OUTSTANDING = 32;
static const int MAX_COHORTS = 256;
static const int TARGETS_PER_COHORT = 4;
static const int MAX_PREFETCH_TRACK = 128;
static const int ISSUE_COOLDOWN = 24;
static const int MAX_COHORT_MEMBERS = 6;

struct MissRecord {
  uint64_t line;
  uint64_t pc;
  uint64_t stamp;
  bool valid;
};

struct Target {
  uint64_t line;
  uint64_t last_issue;
  uint64_t last_train;
  uint32_t evidence;
  uint16_t useful;
  uint16_t wasted;
  uint16_t lead_sum;
  uint16_t lead_samples;
  uint16_t generation;
  bool valid;
};

struct Cohort {
  uint64_t key;
  uint64_t run_start;
  uint64_t last_seen;
  bool valid;
  Target targets[TARGETS_PER_COHORT];
};

struct PrefetchRecord {
  uint64_t line;
  uint64_t issued_at;
  int target_slot;
  uint16_t generation;
  uint8_t state; // 1: awaiting L1 fill, 2: filled and awaiting demand use
  bool valid;
};

struct Member {
  uint64_t key;
  uint64_t stamp;
};

MissRecord outstanding[MAX_OUTSTANDING];
Cohort cohorts[MAX_COHORTS];
PrefetchRecord tracked[MAX_PREFETCH_TRACK];
uint32_t lag_histogram[64];
uint64_t load_events;
uint32_t lag_samples;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

int age_bucket(uint64_t age) {
  if (age <= 8) return 0;
  if (age <= 32) return 1;
  if (age <= 128) return 2;
  return 3;
}

uint64_t cohort_key(int *member_count) {
  Member chosen[MAX_COHORT_MEMBERS];
  int count = 0;
  for (int i = 0; i < MAX_OUTSTANDING; ++i) {
    if (!outstanding[i].valid) continue;
    Member m;
    m.key = mix64(outstanding[i].pc) ^ (uint64_t)age_bucket(load_events - outstanding[i].stamp) * 0x9e3779b97f4a7c15ULL;
    m.stamp = outstanding[i].stamp;
    if (count < MAX_COHORT_MEMBERS) {
      chosen[count++] = m;
    } else {
      int oldest = 0;
      for (int j = 1; j < count; ++j)
        if (chosen[j].stamp < chosen[oldest].stamp) oldest = j;
      if (m.stamp > chosen[oldest].stamp) chosen[oldest] = m;
    }
  }
  *member_count = count;
  if (count < 2) return 0;
  for (int i = 0; i < count; ++i)
    for (int j = i + 1; j < count; ++j)
      if (chosen[j].key < chosen[i].key) {
        Member tmp = chosen[i]; chosen[i] = chosen[j]; chosen[j] = tmp;
      }
  uint64_t h = 0x6a09e667f3bcc909ULL ^ (uint64_t)count;
  for (int i = 0; i < count; ++i)
    h = mix64(h ^ chosen[i].key ^ (uint64_t)(i + 1) * 0x9e3779b97f4a7c15ULL);
  return h ? h : 1;
}

int find_cohort(uint64_t key, bool create) {
  if (!key) return -1;
  int start = (int)(key % MAX_COHORTS);
  for (int n = 0; n < MAX_COHORTS; ++n) {
    int i = (start + n) % MAX_COHORTS;
    if (cohorts[i].valid && cohorts[i].key == key) return i;
    if (!cohorts[i].valid) {
      if (!create) return -1;
      cohorts[i].valid = true;
      cohorts[i].key = key;
      cohorts[i].run_start = load_events;
      cohorts[i].last_seen = load_events;
      return i;
    }
  }
  if (!create) return -1;
  int victim = start;
  for (int n = 1; n < MAX_COHORTS; ++n) {
    int i = (start + n) % MAX_COHORTS;
    if (cohorts[i].last_seen < cohorts[victim].last_seen) victim = i;
  }
  memset(&cohorts[victim], 0, sizeof(Cohort));
  cohorts[victim].valid = true;
  cohorts[victim].key = key;
  cohorts[victim].run_start = load_events;
  cohorts[victim].last_seen = load_events;
  return victim;
}

void touch_cohort(int slot) {
  if (slot < 0) return;
  Cohort &c = cohorts[slot];
  if (load_events - c.last_seen > 12) c.run_start = load_events;
  c.last_seen = load_events;
}

int find_target(Cohort &c, uint64_t line) {
  for (int i = 0; i < TARGETS_PER_COHORT; ++i)
    if (c.targets[i].valid && c.targets[i].line == line) return i;
  return -1;
}

int train_target(Cohort &c, uint64_t line, uint64_t lead) {
  int t = find_target(c, line);
  if (t < 0) {
    int victim = 0;
    for (int i = 0; i < TARGETS_PER_COHORT; ++i) {
      if (!c.targets[i].valid) { victim = i; break; }
      if (c.targets[i].evidence < c.targets[victim].evidence) victim = i;
    }
    Target &x = c.targets[victim];
    uint16_t next_generation = (uint16_t)(x.generation + 1);
    memset(&x, 0, sizeof(x));
    x.generation = next_generation;
    x.valid = true;
    x.line = line;
    t = victim;
  }
  Target &x = c.targets[t];
  if (x.evidence < 65535) ++x.evidence;
  uint64_t bounded_lead = lead > 65535 ? 65535 : lead;
  if (x.lead_samples < 65535) {
    x.lead_sum = (uint16_t)(x.lead_sum + (bounded_lead > 65535 - x.lead_sum ? 65535 - x.lead_sum : bounded_lead));
    ++x.lead_samples;
  } else {
    x.lead_sum = (uint16_t)((uint32_t)x.lead_sum * 7 / 8 + bounded_lead / 8);
  }
  x.last_train = load_events;
  return t;
}

int find_tracked(uint64_t line) {
  for (int i = 0; i < MAX_PREFETCH_TRACK; ++i)
    if (tracked[i].valid && tracked[i].line == line) return i;
  return -1;
}

int alloc_tracked() {
  for (int i = 0; i < MAX_PREFETCH_TRACK; ++i)
    if (!tracked[i].valid) return i;
  int victim = 0;
  for (int i = 1; i < MAX_PREFETCH_TRACK; ++i)
    if (tracked[i].issued_at < tracked[victim].issued_at) victim = i;
  return victim;
}

void update_target_outcome(const PrefetchRecord &r, bool useful) {
  if (r.target_slot < 0 || r.target_slot >= MAX_COHORTS) return;
  Cohort &c = cohorts[r.target_slot];
  if (!c.valid) return;
  for (int i = 0; i < TARGETS_PER_COHORT; ++i) {
    Target &t = c.targets[i];
    if (t.valid && t.line == r.line && t.generation == r.generation) {
      if (useful) { if (t.useful < 65535) ++t.useful; }
      else { if (t.wasted < 65535) ++t.wasted; }
      return;
    }
  }
}

uint64_t required_lag() {
  if (lag_samples < 4) return 8;
  uint32_t rank = (lag_samples * 3 + 3) / 4;
  uint32_t sum = 0;
  for (int i = 0; i < 64; ++i) {
    sum += lag_histogram[i];
    if (sum >= rank) return (uint64_t)i;
  }
  return 63;
}

bool line_is_outstanding(uint64_t line) {
  for (int i = 0; i < MAX_OUTSTANDING; ++i)
    if (outstanding[i].valid && outstanding[i].line == line) return true;
  return false;
}

void add_outstanding(uint64_t line, uint64_t pc) {
  int slot = -1;
  for (int i = 0; i < MAX_OUTSTANDING; ++i) {
    if (outstanding[i].valid && outstanding[i].line == line) return;
    if (!outstanding[i].valid && slot < 0) slot = i;
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < MAX_OUTSTANDING; ++i)
      if (outstanding[i].stamp < outstanding[slot].stamp) slot = i;
  }
  outstanding[slot].valid = true;
  outstanding[slot].line = line;
  outstanding[slot].pc = pc;
  outstanding[slot].stamp = load_events;
}

void remove_outstanding(uint64_t line) {
  for (int i = 0; i < MAX_OUTSTANDING; ++i)
    if (outstanding[i].valid && outstanding[i].line == line) outstanding[i].valid = false;
}

void issue_for_cohort(int slot, uint64_t current_line) {
  if (slot < 0) return;
  Cohort &c = cohorts[slot];
  int order[TARGETS_PER_COHORT];
  int n = 0;
  for (int i = 0; i < TARGETS_PER_COHORT; ++i) {
    Target &t = c.targets[i];
    if (!t.valid || t.line == current_line || t.evidence < 3) continue;
    if (t.last_issue && load_events - t.last_issue < ISSUE_COOLDOWN) continue;
    if (line_is_outstanding(t.line) || find_tracked(t.line) >= 0) continue;
    uint32_t outcomes = (uint32_t)t.useful + t.wasted;
    if (outcomes >= 4 && (uint32_t)t.useful * 2 < t.wasted) continue;
    order[n++] = i;
  }
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j)
      if (c.targets[order[j]].evidence > c.targets[order[i]].evidence) {
        int tmp = order[i]; order[i] = order[j]; order[j] = tmp;
      }

  uint64_t need = required_lag();
  int issued = 0;
  for (int k = 0; k < n && issued < 2; ++k) {
    int ti = order[k];
    Target &t = c.targets[ti];
    uint64_t mean_lead = t.lead_samples ? t.lead_sum / t.lead_samples : 0;
    int fill_l1 = mean_lead >= need;
    if (!fill_l1 && mean_lead < (need + 1) / 2) continue;
    if (prefetch_line(t.line << 6, fill_l1) == 0) continue;
    t.last_issue = load_events;
    if (fill_l1) {
      int p = alloc_tracked();
      tracked[p].valid = true;
      tracked[p].line = t.line;
      tracked[p].issued_at = load_events;
      tracked[p].target_slot = slot;
      tracked[p].generation = t.generation;
      tracked[p].state = 1;
    }
    ++issued;
  }
}
}

void pf_init() {
  memset(outstanding, 0, sizeof(outstanding));
  memset(cohorts, 0, sizeof(cohorts));
  memset(tracked, 0, sizeof(tracked));
  memset(lag_histogram, 0, sizeof(lag_histogram));
  load_events = 0;
  lag_samples = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++load_events;
  uint64_t line = addr >> 6;

  if (useful_prefetch) {
    int p = find_tracked(line);
    if (p >= 0 && tracked[p].state == 2) {
      update_target_outcome(tracked[p], true);
      tracked[p].valid = false;
    }
  }

  int members = 0;
  uint64_t key = cohort_key(&members);
  int cohort_slot = find_cohort(key, false);
  if (cohort_slot >= 0) touch_cohort(cohort_slot);
  issue_for_cohort(cohort_slot, line);

  if (!cache_hit) {
    if (key && members >= 2) {
      cohort_slot = find_cohort(key, true);
      touch_cohort(cohort_slot);
      uint64_t lead = load_events - cohorts[cohort_slot].run_start;
      train_target(cohorts[cohort_slot], line, lead);
    }
    add_outstanding(line, ip);
  }

  for (int i = 0; i < MAX_PREFETCH_TRACK; ++i) {
    if (tracked[i].valid && load_events - tracked[i].issued_at > 1024) {
      if (tracked[i].state == 2) update_target_outcome(tracked[i], false);
      tracked[i].valid = false;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  uint64_t line = addr >> 6;
  remove_outstanding(line);

  if (prefetch) {
    int p = find_tracked(line);
    if (p >= 0 && tracked[p].state == 1) {
      uint64_t lag = load_events - tracked[p].issued_at;
      int bin = lag >= 63 ? 63 : (int)lag;
      ++lag_histogram[bin];
      ++lag_samples;
      tracked[p].state = 2;
    }
  }

  if (evicted_addr != 0) {
    int p = find_tracked(evicted_addr >> 6);
    if (p >= 0 && tracked[p].state == 2) {
      update_target_outcome(tracked[p], false);
      tracked[p].valid = false;
    }
  }
}