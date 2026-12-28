#include "pf_api.h"

namespace {
#define MIN_SUPPORT 2

constexpr int FILL_HISTORY = 24;
constexpr int MAX_FILL_AGE = 8;
constexpr int EPISODE_COUNT = 32;
constexpr int MAX_TARGETS = 2;
constexpr int CONTEXT_BUCKETS = 128;
constexpr int CONTEXT_WAYS = 2;
constexpr int PENDING_COUNT = 128;
constexpr int MIN_EVENT_GAP = 6;
constexpr int MAX_EVENT_GAP = 48;
constexpr int ISSUE_COOLDOWN = 32;

struct FillFingerprint {
  uint32_t serial;
  uint32_t age;
  uint8_t set;
  uint8_t is_prefetch;
  bool valid;
};

struct Target {
  uint64_t line;
  uint32_t last_issue;
  uint32_t last_train;
  uint16_t distance_sum;
  uint8_t support;
  uint8_t distance_samples;
  uint8_t useful;
  uint8_t wasted;
  bool valid;
};

struct Context {
  uint32_t key;
  uint32_t last_touch;
  Target targets[MAX_TARGETS];
  bool valid;
};

struct Episode {
  uint32_t key;
  uint32_t fill_serial;
  uint32_t start_age;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint32_t key;
  bool valid;
  bool filled;
};

FillFingerprint fills[FILL_HISTORY];
Context contexts[CONTEXT_BUCKETS][CONTEXT_WAYS];
Episode episodes[EPISODE_COUNT];
Pending pending[PENDING_COUNT];
uint32_t load_clock;
uint32_t fill_serial;
uint32_t fill_cursor;
uint32_t pending_cursor;

uint32_t pc_class(uint64_t ip) {
  uint64_t h = ip ^ (ip >> 9) ^ (ip >> 19) ^ (ip >> 31);
  return static_cast<uint32_t>(h & 0xffu);
}

uint32_t make_key(uint8_t set, uint8_t is_prefetch, uint64_t ip) {
  return static_cast<uint32_t>(set) |
         (static_cast<uint32_t>(is_prefetch & 1u) << 6) |
         (pc_class(ip) << 7);
}

uint32_t bucket_for(uint32_t key) {
  uint32_t h = key ^ (key >> 7) ^ (key >> 11);
  return h % CONTEXT_BUCKETS;
}

int find_context(uint32_t key) {
  const uint32_t bucket = bucket_for(key);
  for (int w = 0; w < CONTEXT_WAYS; ++w)
    if (contexts[bucket][w].valid && contexts[bucket][w].key == key)
      return w;
  return -1;
}

int get_context(uint32_t key, bool create) {
  const uint32_t bucket = bucket_for(key);
  for (int w = 0; w < CONTEXT_WAYS; ++w) {
    if (contexts[bucket][w].valid && contexts[bucket][w].key == key) {
      contexts[bucket][w].last_touch = load_clock;
      return w;
    }
  }
  if (!create) return -1;

  int victim = -1;
  for (int w = 0; w < CONTEXT_WAYS; ++w) {
    if (!contexts[bucket][w].valid) {
      victim = w;
      break;
    }
  }
  if (victim < 0) {
    victim = (contexts[bucket][0].last_touch <= contexts[bucket][1].last_touch) ? 0 : 1;
  }
  Context &c = contexts[bucket][victim];
  memset(&c, 0, sizeof(c));
  c.valid = true;
  c.key = key;
  c.last_touch = load_clock;
  return victim;
}

int find_target(Context &c, uint64_t line) {
  for (int i = 0; i < MAX_TARGETS; ++i)
    if (c.targets[i].valid && c.targets[i].line == line) return i;
  return -1;
}

int get_target(Context &c, uint64_t line) {
  int slot = find_target(c, line);
  if (slot >= 0) return slot;

  for (int i = 0; i < MAX_TARGETS; ++i) {
    if (!c.targets[i].valid) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    auto strength = [](const Target &t) -> int {
      return static_cast<int>(t.support) + 2 * static_cast<int>(t.useful) -
             3 * static_cast<int>(t.wasted);
    };
    slot = (strength(c.targets[0]) <= strength(c.targets[1])) ? 0 : 1;
  }
  memset(&c.targets[slot], 0, sizeof(c.targets[slot]));
  c.targets[slot].valid = true;
  c.targets[slot].line = line;
  return slot;
}

void learn_target(uint32_t key, uint64_t line, uint32_t distance) {
  if (distance < MIN_EVENT_GAP || distance > MAX_EVENT_GAP) return;
  const int ci = get_context(key, true);
  const uint32_t bucket = bucket_for(key);
  Context &c = contexts[bucket][ci];
  const int ti = get_target(c, line);
  Target &t = c.targets[ti];
  if (t.last_train == load_clock) return;
  t.last_train = load_clock;
  if (t.support < 15) ++t.support;
  if (t.distance_samples < 15) {
    t.distance_sum = static_cast<uint16_t>(t.distance_sum + distance);
    ++t.distance_samples;
  }
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_COUNT; ++i)
    if (pending[i].valid && pending[i].line == line) return i;
  return -1;
}

void feedback(uint32_t key, uint64_t line, int useful) {
  const int way = find_context(key);
  if (way < 0) return;
  Context &c = contexts[bucket_for(key)][way];
  const int ti = find_target(c, line);
  if (ti < 0) return;
  Target &t = c.targets[ti];
  if (useful) {
    if (t.useful < 15) ++t.useful;
  } else {
    if (t.wasted < 15) ++t.wasted;
  }
}

bool episode_exists(uint32_t key, uint32_t serial) {
  for (int i = 0; i < EPISODE_COUNT; ++i)
    if (episodes[i].valid && episodes[i].key == key &&
        episodes[i].fill_serial == serial) return true;
  return false;
}

void add_episode(uint32_t key, uint32_t serial) {
  if (episode_exists(key, serial)) return;
  int slot = -1;
  for (int i = 0; i < EPISODE_COUNT; ++i) {
    if (!episodes[i].valid) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < EPISODE_COUNT; ++i)
      if (episodes[i].start_age < episodes[slot].start_age) slot = i;
  }
  episodes[slot].key = key;
  episodes[slot].fill_serial = serial;
  episodes[slot].start_age = load_clock;
  episodes[slot].valid = true;
}

void train_episodes(uint64_t current_line, int cache_hit) {
  for (int i = 0; i < EPISODE_COUNT; ++i) {
    Episode &e = episodes[i];
    if (!e.valid) continue;
    const uint32_t distance = load_clock - e.start_age;
    if (distance > MAX_EVENT_GAP) {
      e.valid = false;
      continue;
    }
    if (!cache_hit && current_line != 0)
      learn_target(e.key, current_line, distance);
  }
}

void issue_from_recent_fills(uint64_t current_line, uint64_t ip) {
  int best_context = -1;
  int best_target = -1;
  int best_score = -100000;
  uint32_t best_key = 0;
  uint64_t best_line = 0;

  for (int n = 0; n < FILL_HISTORY; ++n) {
    const int idx = (static_cast<int>(fill_cursor) - 1 - n + FILL_HISTORY) % FILL_HISTORY;
    const FillFingerprint &f = fills[idx];
    if (!f.valid) continue;
    const uint32_t age = load_clock - f.age;
    if (age > MAX_FILL_AGE) continue;

    const uint32_t key = make_key(f.set, f.is_prefetch, ip);
    const int way = find_context(key);
    if (way < 0) continue;
    Context &c = contexts[bucket_for(key)][way];
    for (int tix = 0; tix < MAX_TARGETS; ++tix) {
      Target &t = c.targets[tix];
      if (!t.valid || t.support < MIN_SUPPORT || t.distance_samples == 0) continue;
      const uint32_t mean_distance = t.distance_sum / t.distance_samples;
      if (mean_distance < MIN_EVENT_GAP || mean_distance > MAX_EVENT_GAP) continue;
      if (t.line == current_line || find_pending(t.line) >= 0) continue;
      if (load_clock - t.last_issue < ISSUE_COOLDOWN) continue;
      if (t.wasted >= static_cast<uint8_t>(t.useful + 3)) continue;

      int score = static_cast<int>(t.support) * 8 +
                  static_cast<int>(t.useful) * 5 -
                  static_cast<int>(t.wasted) * 7 - static_cast<int>(mean_distance / 8);
      if (score > best_score) {
        best_score = score;
        best_context = way;
        best_target = tix;
        best_key = key;
        best_line = t.line;
      }
    }
  }

  if (best_context < 0 || best_target < 0) return;
  Context &c = contexts[bucket_for(best_key)][best_context];
  Target &t = c.targets[best_target];
  t.last_issue = load_clock;

  const bool has_positive_feedback = (t.useful > t.wasted);
  const int fill_l1 = (has_positive_feedback || t.support >= MIN_SUPPORT + 2) ? 1 : 0;
  if (prefetch_line(best_line << 6, fill_l1) == 0) return;

  int slot = -1;
  for (int i = 0; i < PENDING_COUNT; ++i) {
    if (!pending[i].valid) {
      slot = i;
      break;
    }
  }
  if (slot < 0) slot = static_cast<int>(pending_cursor++ % PENDING_COUNT);
  pending[slot].line = best_line;
  pending[slot].key = best_key;
  pending[slot].valid = true;
  pending[slot].filled = false;
}
}

void pf_init() {
  memset(fills, 0, sizeof(fills));
  memset(contexts, 0, sizeof(contexts));
  memset(episodes, 0, sizeof(episodes));
  memset(pending, 0, sizeof(pending));
  load_clock = 0;
  fill_serial = 0;
  fill_cursor = 0;
  pending_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  ++load_clock;

  if (useful_prefetch) {
    const int p = find_pending(line);
    if (p >= 0) {
      feedback(pending[p].key, line, 1);
      pending[p].valid = false;
    }
  }

  train_episodes(line, cache_hit);
  issue_from_recent_fills(line, ip);

  int considered = 0;
  for (int n = 0; n < FILL_HISTORY && considered < 3; ++n) {
    const int idx = (static_cast<int>(fill_cursor) - 1 - n + FILL_HISTORY) % FILL_HISTORY;
    const FillFingerprint &f = fills[idx];
    if (!f.valid) continue;
    if (load_clock - f.age > 4) continue;
    const uint32_t key = make_key(f.set, f.is_prefetch, ip);
    add_episode(key, f.serial);
    ++considered;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  (void)evicted_addr;
  const uint64_t line = addr >> 6;
  const int existing = find_pending(line);
  if (existing >= 0) {
    if (prefetch) {
      pending[existing].filled = true;
    } else {
      pending[existing].valid = false;
    }
  }

  FillFingerprint &f = fills[fill_cursor % FILL_HISTORY];
  f.serial = ++fill_serial;
  f.age = load_clock;
  f.set = static_cast<uint8_t>(set >= 0 && set < 64 ? set : ((line) & 63));
  f.is_prefetch = static_cast<uint8_t>(prefetch != 0);
  f.valid = true;
  fill_cursor = (fill_cursor + 1) % FILL_HISTORY;

  if (evicted_addr != 0) {
    const int p = find_pending(evicted_addr >> 6);
    if (p >= 0 && pending[p].filled) {
      feedback(pending[p].key, pending[p].line, 0);
      pending[p].valid = false;
    }
  }
}