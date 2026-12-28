#include "pf_api.h"

namespace {
constexpr uint32_t TABLE_SIZE = 320;
constexpr uint32_t WAYS = 4;
constexpr uint32_t SETS = TABLE_SIZE / WAYS;
constexpr uint32_t TARGETS = 4;
constexpr uint32_t SEEN_SIZE = 16;
constexpr uint8_t RESIDENT = 1u;
constexpr uint8_t PENDING = 2u;
constexpr uint8_t PREFETCHED = 4u;
constexpr uint8_t USED = 8u;

struct Target {
  uint64_t line;
  uint8_t support;
  uint8_t utility;
  uint8_t flags;
  uint8_t valid;
};

struct KeyEntry {
  uint64_t key;
  uint32_t age;
  uint8_t valid;
  uint8_t pad[3];
  Target target[TARGETS];
};

struct Episode {
  uint64_t key;
  uint64_t seen[SEEN_SIZE];
  uint8_t active;
  uint8_t seen_count;
  uint8_t hit_run;
  uint8_t accesses_since_miss;
  uint8_t accesses;
};

KeyEntry table[TABLE_SIZE];
Episode episode;
uint8_t recent_misses;
uint32_t clock_tick;

uint32_t mix32(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}

uint32_t popcount8(uint8_t x) {
  uint32_t n = 0;
  while (x != 0) {
    n += x & 1u;
    x >>= 1;
  }
  return n;
}

uint64_t make_key(uint64_t ip, uint32_t set, uint32_t miss_bucket) {
  const uint64_t pc_hash = mix32(ip);
  return (pc_hash << 9) | ((static_cast<uint64_t>(set) & 63u) << 3) |
         (miss_bucket & 7u);
}

uint32_t base_index(uint64_t key) {
  return (mix32(key) % SETS) * WAYS;
}

KeyEntry *find_entry(uint64_t key, bool create) {
  const uint32_t base = base_index(key);
  KeyEntry *victim = &table[base];
  for (uint32_t w = 0; w < WAYS; ++w) {
    KeyEntry &e = table[base + w];
    if (e.valid && e.key == key) {
      e.age = ++clock_tick;
      return &e;
    }
    if (!e.valid) victim = &e;
    else if (victim->valid && e.age < victim->age) victim = &e;
  }
  if (!create) return nullptr;
  memset(victim, 0, sizeof(*victim));
  victim->valid = 1;
  victim->key = key;
  victim->age = ++clock_tick;
  return victim;
}

Target *find_target(KeyEntry &e, uint64_t line) {
  for (uint32_t i = 0; i < TARGETS; ++i)
    if (e.target[i].valid && e.target[i].line == line) return &e.target[i];
  return nullptr;
}

void remember_target(uint64_t key, uint64_t line) {
  bool already_seen = false;
  for (uint32_t i = 0; i < episode.seen_count; ++i) {
    if (episode.seen[i] == line) {
      already_seen = true;
      break;
    }
  }
  if (already_seen) return;
  if (episode.seen_count < SEEN_SIZE)
    episode.seen[episode.seen_count++] = line;

  KeyEntry *e = find_entry(key, true);
  Target *slot = find_target(*e, line);
  if (slot != nullptr) {
    if (slot->support < 7) ++slot->support;
    return;
  }

  Target *victim = nullptr;
  for (uint32_t i = 0; i < TARGETS; ++i) {
    Target &t = e->target[i];
    if (!t.valid) {
      victim = &t;
      break;
    }
    if (victim == nullptr ||
        (static_cast<uint32_t>(t.support) * 2u + t.utility) <
            (static_cast<uint32_t>(victim->support) * 2u + victim->utility))
      victim = &t;
  }
  if (victim != nullptr) {
    memset(victim, 0, sizeof(*victim));
    victim->line = line;
    victim->support = 1;
    victim->valid = 1;
  }
}

void update_miss_history() {
  recent_misses = static_cast<uint8_t>((recent_misses << 1) | 1u);
}

void issue_episode_target(uint64_t key, uint64_t current_line) {
  KeyEntry *e = find_entry(key, false);
  if (e == nullptr) return;

  Target *best = nullptr;
  int best_score = -1;
  for (uint32_t i = 0; i < TARGETS; ++i) {
    Target &t = e->target[i];
    if (!t.valid || t.line == current_line || t.support < 2) continue;
    if (t.flags & (RESIDENT | PENDING)) continue;
    const int score = static_cast<int>(t.support) * 4 + t.utility;
    if (score > best_score) {
      best_score = score;
      best = &t;
    }
  }
  if (best != nullptr && prefetch_line(best->line << 6, 1) != 0)
    best->flags |= PENDING;
}

void train_current_line(uint64_t line) {
  remember_target(episode.key, line);
}

void close_episode() {
  episode.active = 0;
  episode.seen_count = 0;
  episode.hit_run = 0;
  episode.accesses_since_miss = 0;
  episode.accesses = 0;
}

void update_target_fill(uint64_t line, bool is_prefetch) {
  for (uint32_t i = 0; i < TABLE_SIZE; ++i) {
    if (!table[i].valid) continue;
    for (uint32_t j = 0; j < TARGETS; ++j) {
      Target &t = table[i].target[j];
      if (!t.valid || t.line != line) continue;
      t.flags |= RESIDENT;
      t.flags &= static_cast<uint8_t>(~PENDING);
      if (is_prefetch) {
        t.flags |= PREFETCHED;
        t.flags &= static_cast<uint8_t>(~USED);
      } else {
        t.flags &= static_cast<uint8_t>(~PREFETCHED);
      }
    }
  }
}

void update_target_eviction(uint64_t line) {
  for (uint32_t i = 0; i < TABLE_SIZE; ++i) {
    if (!table[i].valid) continue;
    for (uint32_t j = 0; j < TARGETS; ++j) {
      Target &t = table[i].target[j];
      if (!t.valid || t.line != line) continue;
      if ((t.flags & PREFETCHED) && !(t.flags & USED)) {
        if (t.support > 0) --t.support;
        if (t.utility > 0) --t.utility;
      }
      t.flags &= static_cast<uint8_t>(~(RESIDENT | PREFETCHED | USED));
    }
  }
}
} // namespace

void pf_init() {
  memset(table, 0, sizeof(table));
  memset(&episode, 0, sizeof(episode));
  recent_misses = 0;
  clock_tick = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line & 63u);
  const bool hit = cache_hit != 0;
  ++clock_tick;

  if (hit) {
    for (uint32_t i = 0; i < TABLE_SIZE; ++i) {
      if (!table[i].valid) continue;
      Target *t = find_target(table[i], line);
      if (t == nullptr) continue;
      t->flags |= RESIDENT;
      if (useful_prefetch && (t->flags & PREFETCHED)) {
        t->flags |= USED;
        if (t->utility < 7) ++t->utility;
      }
    }
  } else {
    for (uint32_t i = 0; i < TABLE_SIZE; ++i) {
      if (!table[i].valid) continue;
      Target *t = find_target(table[i], line);
      if (t != nullptr) t->flags &= static_cast<uint8_t>(~RESIDENT);
    }
  }

  if (!episode.active && !hit) {
    const uint32_t recent_count = popcount8(recent_misses);
    const uint32_t bucket = recent_count == 0 ? 0 :
                            recent_count == 1 ? 1 :
                            recent_count <= 3 ? 2 : 3;
    episode.key = make_key(ip, set, bucket);
    episode.active = 1;
    episode.seen_count = 0;
    episode.hit_run = 0;
    episode.accesses_since_miss = 0;
    episode.accesses = 0;
    issue_episode_target(episode.key, line);
    train_current_line(line);
    update_miss_history();
    episode.accesses = 1;
    return;
  }

  if (!episode.active) return;

  if (!hit) {
    issue_episode_target(episode.key, line);
    train_current_line(line);
    episode.hit_run = 0;
    episode.accesses_since_miss = 0;
    update_miss_history();
  } else {
    train_current_line(line);
    if (episode.hit_run < 255) ++episode.hit_run;
    if (episode.accesses_since_miss < 255) ++episode.accesses_since_miss;
  }
  if (episode.accesses < 255) ++episode.accesses;

  if (episode.hit_run >= 3 || episode.accesses_since_miss >= 8 ||
      episode.accesses >= 24)
    close_episode();
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) update_target_eviction(evicted_addr >> 6);
  update_target_fill(addr >> 6, prefetch != 0);
}