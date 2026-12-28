#include "pf_api.h"

namespace {
constexpr int CONTEXT_WINDOW = 24;
constexpr int CONTEXT_BUCKETS = 128;
constexpr int CONTEXT_WAYS = 2;
constexpr int TARGETS_PER_CONTEXT = 3;
constexpr int ACTIVE_WINDOWS = 4;
constexpr int REQUEST_BUCKETS = 64;
constexpr int REQUEST_WAYS = 2;
constexpr int NUM_SETS = 64;
constexpr int WAYS = 12;
constexpr uint64_t HISTORY_MASK = (1ULL << 56) - 1;

struct Target {
  uint64_t line;
  uint8_t average_delay;
  uint8_t support;
  uint8_t useful;
  uint8_t failed;
  uint8_t valid;
};

struct ContextEntry {
  uint64_t key;
  uint32_t stamp;
  uint8_t valid;
  Target targets[TARGETS_PER_CONTEXT];
};

struct ActiveWindow {
  uint64_t key;
  uint8_t age;
  uint8_t valid;
};

// state: 1 = L2-only request, 2 = filled in L1 and awaiting a result.
struct RequestEntry {
  uint64_t line;
  uint64_t key;
  uint32_t stamp;
  uint8_t state;
  uint8_t valid;
};

ContextEntry context_table[CONTEXT_BUCKETS * CONTEXT_WAYS];
ActiveWindow windows[ACTIVE_WINDOWS];
RequestEntry requests[REQUEST_BUCKETS * REQUEST_WAYS];
uint64_t resident_lines[NUM_SETS * WAYS];
uint8_t resident_valid[NUM_SETS * WAYS];
uint64_t history = 0;
uint8_t history_count = 0;
uint32_t clock_count = 0;

uint32_t mix32(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  x *= 0xc4ceb9fe1a85ec53ULL;
  x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int context_bucket(uint64_t key) {
  return static_cast<int>(mix32(key) & (CONTEXT_BUCKETS - 1));
}

ContextEntry* find_context(uint64_t key, bool create) {
  const int base = context_bucket(key) * CONTEXT_WAYS;
  int victim = base;
  for (int w = 0; w < CONTEXT_WAYS; ++w) {
    ContextEntry& e = context_table[base + w];
    if (e.valid && e.key == key) {
      e.stamp = clock_count;
      return &e;
    }
    if (!e.valid) {
      victim = base + w;
      break;
    }
    if (context_table[victim].valid && e.stamp < context_table[victim].stamp)
      victim = base + w;
  }
  if (!create) return nullptr;
  ContextEntry& e = context_table[victim];
  memset(&e, 0, sizeof(e));
  e.valid = 1;
  e.key = key;
  e.stamp = clock_count;
  return &e;
}

int target_strength(const Target& t) {
  return static_cast<int>(t.support) + 2 * static_cast<int>(t.useful) -
         2 * static_cast<int>(t.failed);
}

void train_target(uint64_t key, uint64_t line, uint8_t delay) {
  ContextEntry* e = find_context(key, true);
  int slot = -1;
  for (int i = 0; i < TARGETS_PER_CONTEXT; ++i) {
    if (e->targets[i].valid && e->targets[i].line == line) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    for (int i = 0; i < TARGETS_PER_CONTEXT; ++i) {
      if (!e->targets[i].valid) {
        slot = i;
        break;
      }
    }
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < TARGETS_PER_CONTEXT; ++i)
      if (target_strength(e->targets[i]) < target_strength(e->targets[slot])) slot = i;
    if (target_strength(e->targets[slot]) > 1) return;
    memset(&e->targets[slot], 0, sizeof(e->targets[slot]));
  }

  Target& t = e->targets[slot];
  if (!t.valid) {
    memset(&t, 0, sizeof(t));
    t.valid = 1;
    t.line = line;
    t.average_delay = delay;
    t.support = 1;
  } else {
    const unsigned old_support = t.support;
    t.average_delay = static_cast<uint8_t>(
        (static_cast<unsigned>(t.average_delay) * old_support + delay) /
        (old_support + 1U));
    if (t.support < 7) ++t.support;
  }
}

int request_bucket(uint64_t line) {
  return static_cast<int>(mix32(line) & (REQUEST_BUCKETS - 1));
}

int find_request(uint64_t line) {
  const int base = request_bucket(line) * REQUEST_WAYS;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    const int i = base + w;
    if (requests[i].valid && requests[i].line == line) return i;
  }
  return -1;
}

void remember_request(uint64_t line, uint64_t key, uint8_t state) {
  const int base = request_bucket(line) * REQUEST_WAYS;
  int slot = base;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    const int i = base + w;
    if (requests[i].valid && requests[i].line == line) {
      slot = i;
      break;
    }
    if (!requests[i].valid) {
      slot = i;
      break;
    }
    if (requests[i].stamp < requests[slot].stamp) slot = i;
  }
  RequestEntry& r = requests[slot];
  r.line = line;
  r.key = key;
  r.stamp = clock_count;
  r.state = state;
  r.valid = 1;
}

void update_feedback(uint64_t key, uint64_t line, bool useful) {
  ContextEntry* e = find_context(key, false);
  if (e == nullptr) return;
  for (int i = 0; i < TARGETS_PER_CONTEXT; ++i) {
    Target& t = e->targets[i];
    if (!t.valid || t.line != line) continue;
    if (useful) {
      if (t.useful < 7) ++t.useful;
      if (t.failed > 0) --t.failed;
    } else {
      if (t.failed < 7) ++t.failed;
      if (t.support > 0) --t.support;
    }
    return;
  }
}

bool line_is_resident(uint64_t line) {
  const int set = static_cast<int>(line & (NUM_SETS - 1));
  const int base = set * WAYS;
  for (int way = 0; way < WAYS; ++way) {
    const int i = base + way;
    if (resident_valid[i] && resident_lines[i] == line) return true;
  }
  return false;
}

bool request_is_recent(uint64_t line) {
  const int i = find_request(line);
  if (i < 0) return false;
  RequestEntry& r = requests[i];
  if (r.state != 2 && clock_count - r.stamp > 4U * CONTEXT_WINDOW) {
    r.valid = 0;
    return false;
  }
  return true;
}

void add_window(uint64_t key) {
  int slot = -1;
  for (int i = 0; i < ACTIVE_WINDOWS; ++i) {
    if (!windows[i].valid) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < ACTIVE_WINDOWS; ++i)
      if (windows[i].age > windows[slot].age) slot = i;
  }
  windows[slot].key = key;
  windows[slot].age = 0;
  windows[slot].valid = 1;
}
}

void pf_init() {
  memset(context_table, 0, sizeof(context_table));
  memset(windows, 0, sizeof(windows));
  memset(requests, 0, sizeof(requests));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  history = 0;
  history_count = 0;
  clock_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++clock_count;
  const uint64_t line = addr >> 6;
  const uint64_t context_key = history;

  const int req = find_request(line);
  if (req >= 0) {
    if (useful_prefetch) update_feedback(requests[req].key, line, true);
    requests[req].valid = 0;
  }

  // Each earlier miss observes subsequent demand misses for a bounded window.
  for (int i = 0; i < ACTIVE_WINDOWS; ++i) {
    ActiveWindow& w = windows[i];
    if (!w.valid) continue;
    if (w.age < 255) ++w.age;
    if (w.age > CONTEXT_WINDOW) {
      w.valid = 0;
      continue;
    }
    if (!cache_hit && line != 0) train_target(w.key, line, w.age);
  }

  // Query on every load, using only the preceding hit/miss-and-set history.
  ContextEntry* e = find_context(context_key, false);
  if (e != nullptr) {
    int best = -1;
    int best_score = -100000;
    for (int i = 0; i < TARGETS_PER_CONTEXT; ++i) {
      const Target& t = e->targets[i];
      if (!t.valid || t.support < 2 || t.failed > t.useful + 2) continue;
      if (t.line == line || line_is_resident(t.line) || request_is_recent(t.line)) continue;
      const int score = 4 * static_cast<int>(t.support) +
                        3 * static_cast<int>(t.useful) -
                        5 * static_cast<int>(t.failed) +
                        (t.average_delay >= 4 ? 1 : 0);
      if (score > best_score) {
        best = i;
        best_score = score;
      }
    }
    if (best >= 0) {
      const Target& t = e->targets[best];
      const bool strong = t.useful >= 2 && t.useful > t.failed;
      const int fill_l1 = strong ? 1 : 0;
      if (prefetch_line(t.line << 6, fill_l1) != 0)
        remember_request(t.line, context_key, strong ? 2 : 1);
    }
  }

  if (!cache_hit) add_window(context_key);

  const uint64_t symbol = static_cast<uint64_t>((line & 63U) | (cache_hit ? 0U : 64U));
  history = ((history << 7) | symbol) & HISTORY_MASK;
  if (history_count < 8) ++history_count;
  (void)history_count;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int r = find_request(evicted_line);
    if (r >= 0) {
      if (requests[r].state == 2)
        update_feedback(requests[r].key, evicted_line, false);
      requests[r].valid = 0;
    }
  }

  if (set >= 0 && set < NUM_SETS && way >= 0 && way < WAYS) {
    const int i = set * WAYS + way;
    resident_lines[i] = line;
    resident_valid[i] = 1;
  }

  const int r = find_request(line);
  if (r >= 0) {
    if (prefetch) {
      requests[r].state = 2;
      requests[r].stamp = clock_count;
    } else {
      requests[r].valid = 0;
    }
  }
}