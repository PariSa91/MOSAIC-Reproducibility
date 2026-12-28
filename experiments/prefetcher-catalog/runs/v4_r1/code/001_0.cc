#include "pf_api.h"

namespace {
#define SHADOW_LIFE 256

constexpr int PC_CLASSES = 32;
constexpr int PRESSURE_BUCKETS = 4;
constexpr int CLASS_COUNT = PC_CLASSES * PRESSURE_BUCKETS;
constexpr int TARGETS_PER_CLASS = 8;
constexpr int META_BUCKETS = 2048;
constexpr int META_WAYS = 4;

struct Target {
  uint64_t line;
  uint64_t stamp;
  bool valid;
  bool resident;
  bool inflight;
  bool prefetched;
  bool used;
  bool awaiting_revisit;
};

struct LineMeta {
  uint64_t line;
  uint64_t stamp;
  int class_id;
  bool valid;
  bool resident;
  bool inflight;
  bool prefetched;
  bool used;
};

Target targets[CLASS_COUNT][TARGETS_PER_CLASS];
LineMeta metadata[META_BUCKETS][META_WAYS];
uint8_t confidence[CLASS_COUNT];
uint8_t revisits[CLASS_COUNT];
uint8_t unused_evictions[CLASS_COUNT];
uint8_t occupancy[64];
uint8_t target_cursor[CLASS_COUNT];
uint64_t event_clock;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

int make_class(uint64_t ip, uint64_t line) {
  const int pc_class = static_cast<int>(mix64(ip) % PC_CLASSES);
  const int set = static_cast<int>(line & 63ULL);
  int pressure = occupancy[set];
  int bucket = pressure / 3;
  if (bucket > 3) bucket = 3;
  return pc_class * PRESSURE_BUCKETS + bucket;
}

int meta_bucket(uint64_t line) {
  return static_cast<int>(mix64(line) % META_BUCKETS);
}

LineMeta* find_meta(uint64_t line) {
  LineMeta* bucket = metadata[meta_bucket(line)];
  for (int w = 0; w < META_WAYS; ++w)
    if (bucket[w].valid && bucket[w].line == line) return &bucket[w];
  return nullptr;
}

LineMeta* get_meta(uint64_t line, int class_id) {
  LineMeta* bucket = metadata[meta_bucket(line)];
  LineMeta* victim = &bucket[0];
  for (int w = 0; w < META_WAYS; ++w) {
    if (bucket[w].valid && bucket[w].line == line) {
      bucket[w].stamp = event_clock;
      return &bucket[w];
    }
    if (!bucket[w].valid) {
      victim = &bucket[w];
      break;
    }
    if (bucket[w].stamp < victim->stamp) victim = &bucket[w];
  }
  memset(victim, 0, sizeof(*victim));
  victim->valid = true;
  victim->line = line;
  victim->class_id = class_id;
  victim->stamp = event_clock;
  return victim;
}

int find_target(int class_id, uint64_t line) {
  if (class_id < 0 || class_id >= CLASS_COUNT) return -1;
  for (int i = 0; i < TARGETS_PER_CLASS; ++i)
    if (targets[class_id][i].valid && targets[class_id][i].line == line) return i;
  return -1;
}

int install_target(int class_id, uint64_t line) {
  int found = find_target(class_id, line);
  if (found >= 0) {
    targets[class_id][found].stamp = event_clock;
    return found;
  }
  int victim = 0;
  for (int i = 0; i < TARGETS_PER_CLASS; ++i) {
    if (!targets[class_id][i].valid) {
      victim = i;
      goto chosen;
    }
    if (targets[class_id][i].stamp < targets[class_id][victim].stamp) victim = i;
  }
chosen:
  memset(&targets[class_id][victim], 0, sizeof(Target));
  targets[class_id][victim].valid = true;
  targets[class_id][victim].line = line;
  targets[class_id][victim].stamp = event_clock;
  return victim;
}

void add_confidence(int class_id, int amount) {
  if (class_id < 0 || class_id >= CLASS_COUNT) return;
  int value = confidence[class_id] + amount;
  confidence[class_id] = static_cast<uint8_t>(value > 15 ? 15 : value);
}

void expire_pending() {
  const uint64_t pending_life = SHADOW_LIFE / 2;
  for (int c = 0; c < CLASS_COUNT; ++c) {
    for (int i = 0; i < TARGETS_PER_CLASS; ++i) {
      Target& t = targets[c][i];
      if (t.valid && event_clock - t.stamp > SHADOW_LIFE) {
        t.valid = false;
        continue;
      }
      if (t.valid && t.inflight && event_clock - t.stamp > pending_life)
        t.inflight = false;
    }
  }
}
}

void pf_init() {
  memset(targets, 0, sizeof(targets));
  memset(metadata, 0, sizeof(metadata));
  memset(confidence, 0, sizeof(confidence));
  memset(revisits, 0, sizeof(revisits));
  memset(unused_evictions, 0, sizeof(unused_evictions));
  memset(occupancy, 0, sizeof(occupancy));
  memset(target_cursor, 0, sizeof(target_cursor));
  event_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++event_clock;
  expire_pending();

  const uint64_t line = addr >> 6;
  const int current_class = make_class(ip, line);
  const int target_class = current_class;
  const int target_index = find_target(target_class, line);
  LineMeta* meta = find_meta(line);

  if (target_index >= 0) {
    Target& t = targets[target_class][target_index];
    t.stamp = event_clock;
    if (cache_hit) t.resident = true;
    if (!cache_hit && t.awaiting_revisit) {
      t.awaiting_revisit = false;
      if (revisits[target_class] < 15) ++revisits[target_class];
      add_confidence(target_class, 2);
    }
  }

  if (meta != nullptr) {
    meta->stamp = event_clock;
    if (useful_prefetch && meta->prefetched && !meta->used) {
      meta->used = true;
      meta->prefetched = false;
      add_confidence(meta->class_id, -1);
      if (meta->class_id >= 0 && meta->class_id < CLASS_COUNT) {
        int ti = find_target(meta->class_id, line);
        if (ti >= 0) {
          targets[meta->class_id][ti].used = true;
          targets[meta->class_id][ti].prefetched = false;
          targets[meta->class_id][ti].awaiting_revisit = false;
        }
      }
    }
    if (cache_hit) {
      meta->resident = true;
      meta->inflight = false;
    } else {
      // A demand has arrived for this line; an L2-only request is no longer pending.
      meta->inflight = false;
    }
  }

  // A class with repeated lifecycle evidence considers only its retained exact-line targets.
  if (confidence[current_class] < 4 || revisits[current_class] == 0) return;

  int chosen = -1;
  for (int n = 0; n < TARGETS_PER_CLASS; ++n) {
    const int i = (target_cursor[current_class] + n) % TARGETS_PER_CLASS;
    Target& t = targets[current_class][i];
    if (!t.valid || event_clock - t.stamp > SHADOW_LIFE || t.line == line) continue;
    if (t.resident || t.inflight) continue;
    LineMeta* tm = find_meta(t.line);
    if (tm != nullptr && (tm->resident || tm->inflight)) continue;
    chosen = i;
    break;
  }
  if (chosen < 0) return;

  Target& t = targets[current_class][chosen];
  const uint64_t pf_addr = t.line << 6;
  const bool prefer_l2 = unused_evictions[current_class] > revisits[current_class];
  const int accepted = prefetch_line(pf_addr, prefer_l2 ? 0 : 1);
  if (accepted != 0) {
    t.inflight = true;
    t.stamp = event_clock;
    target_cursor[current_class] = static_cast<uint8_t>((chosen + 1) % TARGETS_PER_CLASS);
    LineMeta* pm = get_meta(t.line, current_class);
    pm->class_id = current_class;
    pm->inflight = true;
    pm->resident = false;
    pm->stamp = event_clock;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  ++event_clock;
  const uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    LineMeta* old_meta = find_meta(old_line);
    if (old_meta != nullptr) {
      old_meta->resident = false;
      old_meta->inflight = false;
      const int c = old_meta->class_id;
      int ti = find_target(c, old_line);
      if (old_meta->prefetched && !old_meta->used) {
        if (ti < 0) ti = install_target(c, old_line);
        Target& t = targets[c][ti];
        t.awaiting_revisit = true;
        t.prefetched = true;
        t.used = false;
        t.resident = false;
        t.inflight = false;
        t.stamp = event_clock;
        add_confidence(c, 1);
        if (unused_evictions[c] < 15) ++unused_evictions[c];
      } else if (ti >= 0) {
        targets[c][ti].resident = false;
        targets[c][ti].inflight = false;
        targets[c][ti].stamp = event_clock;
      }
      old_meta->prefetched = false;
      old_meta->used = false;
    }
  }

  LineMeta* meta = find_meta(line);
  if (meta == nullptr) meta = get_meta(line, make_class(0, line));
  meta->resident = true;
  meta->inflight = false;
  meta->stamp = event_clock;
  if (prefetch) {
    meta->prefetched = true;
    meta->used = false;
  } else {
    meta->prefetched = false;
    meta->used = false;
  }

  const int c = meta->class_id;
  const int ti = find_target(c, line);
  if (ti >= 0) {
    Target& t = targets[c][ti];
    t.resident = true;
    t.inflight = false;
    t.stamp = event_clock;
    if (prefetch) {
      t.prefetched = true;
      t.used = false;
    } else {
      t.prefetched = false;
      t.used = false;
    }
  }

  if (set >= 0 && set < 64) {
    if (evicted_addr == 0) {
      if (occupancy[set] < 12) ++occupancy[set];
    } else if (occupancy[set] == 0) {
      occupancy[set] = 12;
    }
  }
}