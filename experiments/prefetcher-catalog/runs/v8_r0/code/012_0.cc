#include "pf_api.h"

namespace {
// Behavioral parameter: the number of matching phase observations before
// a candidate may be issued. Safe to vary independently of table geometry.
static const int MIN_PHASE_OBSERVATIONS = 3;

static const int SETS = 64;
static const int WAYS = 12;
static const int HISTORY = 3;
static const int MODEL_SIZE = 2048;
static const int REQUEST_SIZE = 512;
static const uint64_t REQUEST_LIFETIME = 4096;

struct SetHistory {
  uint64_t event[HISTORY];
  uint8_t count;
  uint8_t next;
};

struct ModelEntry {
  uint64_t key;
  uint64_t target;
  uint8_t observations;
  uint8_t successes;
  uint8_t failures;
  bool valid;
};

struct RequestEntry {
  uint64_t line;
  uint64_t key;
  uint64_t age;
  uint8_t set;
  uint8_t l1;
  bool valid;
};

struct ResidentEntry {
  uint64_t line;
  bool valid;
};

SetHistory history[SETS];
ModelEntry model[MODEL_SIZE];
RequestEntry requests[REQUEST_SIZE];
ResidentEntry resident[SETS][WAYS];
uint64_t tick;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

uint64_t line_signature(uint64_t line) {
  return mix64(line >> 6);
}

void append_event(int set, uint64_t event) {
  SetHistory &h = history[set];
  h.event[h.next] = event;
  h.next = (uint8_t)((h.next + 1) % HISTORY);
  if (h.count < HISTORY) ++h.count;
}

uint64_t phase_key(int set) {
  const SetHistory &h = history[set];
  uint64_t x = 0x9e3779b97f4a7c15ULL ^ (uint64_t)set;
  x = mix64(x ^ h.count);
  // Read oldest to newest, so equal recent suffixes have equal keys.
  int start = (h.count == HISTORY) ? h.next : 0;
  for (int i = 0; i < h.count; ++i) {
    int pos = (start + i) % HISTORY;
    x = mix64(x ^ h.event[pos] ^ (0x517cc1b727220a95ULL * (uint64_t)(i + 1)));
  }
  return x ? x : 1;
}

int find_model(uint64_t key) {
  int i = (int)(mix64(key) % MODEL_SIZE);
  if (model[i].valid && model[i].key == key) return i;
  return -1;
}

void train(uint64_t key, uint64_t target) {
  int i = (int)(mix64(key) % MODEL_SIZE);
  ModelEntry &e = model[i];
  if (!e.valid || e.key != key) {
    e.key = key;
    e.target = target;
    e.observations = 1;
    e.successes = 0;
    e.failures = 0;
    e.valid = true;
    return;
  }
  if (e.target == target) {
    if (e.observations < 31) ++e.observations;
  } else {
    // Retain a stable successor, but let repeated contrary observations
    // replace a stale or phase-aliased association.
    if (e.observations > 1) {
      --e.observations;
    } else {
      e.target = target;
      e.observations = 1;
      e.successes = 0;
      e.failures = 0;
    }
  }
}

void outcome(uint64_t key, bool success) {
  int i = find_model(key);
  if (i < 0) return;
  ModelEntry &e = model[i];
  if (success) {
    if (e.successes < 15) ++e.successes;
    if (e.failures) --e.failures;
  } else {
    if (e.failures < 15) ++e.failures;
    if (e.successes) --e.successes;
  }
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUEST_SIZE; ++i) {
    if (requests[i].valid && tick - requests[i].age > REQUEST_LIFETIME)
      requests[i].valid = false;
    if (requests[i].valid && requests[i].line == line) return i;
  }
  return -1;
}

void remember_request(uint64_t line, uint64_t key, int set, int l1) {
  int slot = -1;
  for (int i = 0; i < REQUEST_SIZE; ++i) {
    if (!requests[i].valid) { slot = i; break; }
    if (slot < 0 || requests[i].age < requests[slot].age) slot = i;
  }
  RequestEntry &r = requests[slot];
  r.line = line;
  r.key = key;
  r.age = tick;
  r.set = (uint8_t)set;
  r.l1 = (uint8_t)l1;
  r.valid = true;
}

bool is_resident(uint64_t line, int set) {
  for (int w = 0; w < WAYS; ++w)
    if (resident[set][w].valid && resident[set][w].line == line) return true;
  return false;
}

void remove_resident(uint64_t line, int set) {
  for (int w = 0; w < WAYS; ++w) {
    if (resident[set][w].valid && resident[set][w].line == line) {
      resident[set][w].valid = false;
      return;
    }
  }
}

void install_resident(uint64_t line, int set, int way) {
  if (way < 0 || way >= WAYS) return;
  resident[set][way].line = line;
  resident[set][way].valid = true;
}

void consider_phase(int set, uint64_t current_line) {
  uint64_t key = phase_key(set);
  int mi = find_model(key);
  if (mi < 0) return;
  ModelEntry &e = model[mi];
  if (e.observations < MIN_PHASE_OBSERVATIONS || e.target == current_line) return;

  uint64_t target = e.target;
  int target_set = (int)(target & (SETS - 1));
  if (target_set != set || is_resident(target, set) || find_request(target) >= 0) return;

  // Repeated phase observations are the admission evidence. Delayed outcomes
  // determine placement: unvalidated candidates stay in L2; validated ones
  // may consume an L1 way when their failure history is low.
  int fill_l1 = (e.successes >= 2 && e.failures <= 2) ? 1 : 0;
  if (prefetch_line(target << 6, fill_l1))
    remember_request(target, key, set, fill_l1);
}

uint64_t demand_event(uint64_t line, int cache_hit, int useful) {
  uint64_t cls = (cache_hit ? 1ULL : 0ULL) | (useful ? 2ULL : 0ULL);
  return mix64(line_signature(line) ^ (0xd6e8feb86659fd93ULL + cls));
}

uint64_t fill_event(uint64_t line, uint64_t evicted, int prefetch) {
  uint64_t a = line_signature(line);
  uint64_t b = evicted ? line_signature(evicted >> 6) : 0x243f6a8885a308d3ULL;
  return mix64(a ^ (b + 0x9e3779b97f4a7c15ULL) ^ (prefetch ? 0xa5a5a5a5a5a5a5a5ULL : 0));
}
} // namespace

void pf_init() {
  memset(history, 0, sizeof(history));
  memset(model, 0, sizeof(model));
  memset(requests, 0, sizeof(requests));
  memset(resident, 0, sizeof(resident));
  tick = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++tick;
  uint64_t line = addr >> 6;
  int set = (int)(line & (SETS - 1));

  int ri = find_request(line);
  if (ri >= 0) {
    RequestEntry saved = requests[ri];
    if (useful_prefetch) outcome(saved.key, true);
    else if (!cache_hit) outcome(saved.key, false);
    requests[ri].valid = false;
  }

  // Learn the successor of the phase that preceded this demand, then add the
  // demand event and consult the resulting phase for a later reentry.
  uint64_t preceding = phase_key(set);
  train(preceding, line);
  append_event(set, demand_event(line, cache_hit, useful_prefetch));
  consider_phase(set, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  uint64_t line = addr >> 6;
  if (set < 0 || set >= SETS) set = (int)(line & (SETS - 1));
  ++tick;

  if (evicted_addr != 0) {
    uint64_t old_line = evicted_addr >> 6;
    remove_resident(old_line, set);
    int ri = find_request(old_line);
    if (ri >= 0) {
      outcome(requests[ri].key, false);
      requests[ri].valid = false;
    }
  }

  install_resident(line, set, way);
  append_event(set, fill_event(line, evicted_addr, prefetch));

  if (prefetch) {
    int ri = find_request(line);
    if (ri >= 0) {
      requests[ri].l1 = 1;
      requests[ri].set = (uint8_t)set;
    }
  }
}