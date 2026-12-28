#include "pf_api.h"

namespace {
#define MISS_GAP_WINDOW 8

constexpr int CLASS_COUNT = 64;
constexpr int DELTAS_PER_CLASS = 8;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int REQUEST_BUCKETS = 128;
constexpr int REQUEST_WAYS = 2;
constexpr uint32_t ACCEPTED_LIFETIME = 512;
constexpr uint32_t REFUSED_LIFETIME = 6;

struct DeltaEntry {
  int64_t delta;
  uint8_t confidence;
  uint8_t valid;
};

struct ClassEntry {
  uint64_t tag;
  uint64_t last_line;
  uint32_t last_touch;
  DeltaEntry deltas[DELTAS_PER_CLASS];
  uint8_t valid;
  uint8_t have_last;
  uint8_t last_was_miss;
  uint8_t miss_burst;
  uint8_t useful_score;
  uint8_t bad_score;
};

struct RequestEntry {
  uint64_t line;
  uint32_t stamp;
  uint8_t owner;
  uint8_t valid;
  uint8_t accepted;
};

ClassEntry classes[CLASS_COUNT];
RequestEntry requests[REQUEST_BUCKETS * REQUEST_WAYS];
uint64_t resident_lines[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint8_t resident_prefetched[SETS * WAYS];
uint8_t resident_owner[SETS * WAYS];
uint8_t resident_used[SETS * WAYS];
uint32_t load_clock;

uint32_t mix32(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int request_bucket(uint64_t line) {
  return static_cast<int>((line * 11400714819323198485ULL >> 57) &
                          (REQUEST_BUCKETS - 1));
}

int find_request(uint64_t line) {
  const int base = request_bucket(line) * REQUEST_WAYS;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    RequestEntry& r = requests[base + w];
    const uint32_t lifetime = r.accepted ? ACCEPTED_LIFETIME : REFUSED_LIFETIME;
    if (r.valid && static_cast<uint32_t>(load_clock - r.stamp) > lifetime)
      r.valid = 0;
    if (r.valid && r.line == line) return base + w;
  }
  return -1;
}

void remember_request(uint64_t line, int owner, bool accepted) {
  const int base = request_bucket(line) * REQUEST_WAYS;
  int victim = base;
  for (int w = 0; w < REQUEST_WAYS; ++w) {
    const int i = base + w;
    RequestEntry& r = requests[i];
    const uint32_t lifetime = r.accepted ? ACCEPTED_LIFETIME : REFUSED_LIFETIME;
    if (r.valid && static_cast<uint32_t>(load_clock - r.stamp) > lifetime)
      r.valid = 0;
    if (r.valid && r.line == line) {
      victim = i;
      break;
    }
    if (!r.valid) {
      victim = i;
      break;
    }
    if (static_cast<uint32_t>(load_clock - r.stamp) >
        static_cast<uint32_t>(load_clock - requests[victim].stamp))
      victim = i;
  }
  RequestEntry& r = requests[victim];
  r.line = line;
  r.stamp = load_clock;
  r.owner = static_cast<uint8_t>(owner);
  r.valid = 1;
  r.accepted = accepted ? 1 : 0;
}

bool line_is_resident(uint64_t line) {
  const int base = static_cast<int>(line & (SETS - 1)) * WAYS;
  for (int w = 0; w < WAYS; ++w) {
    const int i = base + w;
    if (resident_valid[i] && resident_lines[i] == line) return true;
  }
  return false;
}

void adjust_useful(int owner, int amount) {
  if (owner < 0 || owner >= CLASS_COUNT || !classes[owner].valid) return;
  int v = static_cast<int>(classes[owner].useful_score) + amount;
  if (v < 0) v = 0;
  if (v > 15) v = 15;
  classes[owner].useful_score = static_cast<uint8_t>(v);
}

void adjust_bad(int owner, int amount) {
  if (owner < 0 || owner >= CLASS_COUNT || !classes[owner].valid) return;
  int v = static_cast<int>(classes[owner].bad_score) + amount;
  if (v < 0) v = 0;
  if (v > 15) v = 15;
  classes[owner].bad_score = static_cast<uint8_t>(v);
}

bool issue_prefetch(uint64_t line, int owner, int fill_l1) {
  if (line_is_resident(line) || find_request(line) >= 0) return false;
  const bool accepted = prefetch_line(line << 6, fill_l1) != 0;
  remember_request(line, owner, accepted);
  if (accepted) {
    if (classes[owner].bad_score) --classes[owner].bad_score;
  } else {
    adjust_bad(owner, 1);
  }
  return accepted;
}

void train_delta(ClassEntry& c, int64_t delta) {
  if (delta == 0 || delta > 256 || delta < -256) return;
  int slot = -1;
  int victim = 0;
  for (int i = 0; i < DELTAS_PER_CLASS; ++i) {
    DeltaEntry& d = c.deltas[i];
    if (d.valid && d.delta == delta) {
      slot = i;
      break;
    }
    if (!d.valid) {
      victim = i;
      slot = i;
      break;
    }
    if (d.confidence < c.deltas[victim].confidence) victim = i;
  }
  if (slot < 0) {
    slot = victim;
    c.deltas[slot].delta = delta;
    c.deltas[slot].confidence = 0;
    c.deltas[slot].valid = 1;
  }
  if (c.deltas[slot].confidence < 15) ++c.deltas[slot].confidence;
}

void penalize_unused_prefetch(uint64_t line, int owner) {
  adjust_bad(owner, 2);
  // An unused eviction also slightly lowers this class's future aggressiveness.
  adjust_useful(owner, -1);
  (void)line;
}
}

void pf_init() {
  memset(classes, 0, sizeof(classes));
  memset(requests, 0, sizeof(requests));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(resident_prefetched, 0, sizeof(resident_prefetched));
  memset(resident_owner, 0, sizeof(resident_owner));
  memset(resident_used, 0, sizeof(resident_used));
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;
  const int ci = static_cast<int>(mix32(ip) & (CLASS_COUNT - 1));
  ClassEntry& c = classes[ci];

  if (!c.valid || c.tag != ip) {
    memset(&c, 0, sizeof(c));
    c.valid = 1;
    c.tag = ip;
    c.useful_score = 6;
  }
  c.last_touch = load_clock;

  const int pending = find_request(line);
  if (pending >= 0) requests[pending].valid = 0;
  if (useful_prefetch) {
    adjust_useful(ci, 2);
    const int base = static_cast<int>(line & (SETS - 1)) * WAYS;
    for (int w = 0; w < WAYS; ++w) {
      const int i = base + w;
      if (resident_valid[i] && resident_lines[i] == line && resident_prefetched[i])
        resident_used[i] = 1;
    }
  }

  const bool miss = cache_hit == 0;
  if (miss) {
    if (c.last_was_miss &&
        static_cast<uint32_t>(load_clock - c.last_touch) <= MISS_GAP_WINDOW) {
      // c.last_touch is refreshed above; use the previous callback distance below
      // through the saved burst state instead of relying on wall-clock timing.
      if (c.miss_burst < 15) ++c.miss_burst;
    } else {
      if (c.miss_burst > 1) c.miss_burst = static_cast<uint8_t>(c.miss_burst - 1);
      else c.miss_burst = 1;
    }
  } else if (c.miss_burst) {
    --c.miss_burst;
  }

  // Learn a small multi-target transition distribution from observed load
  // addresses, reinforcing transitions that touch at least one demand miss.
  if (c.have_last && c.last_line != line && (miss || c.last_was_miss)) {
    const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(c.last_line);
    train_delta(c, delta);
  }
  c.last_line = line;
  c.have_last = 1;
  c.last_was_miss = miss ? 1 : 0;

  // The miss-streak opportunity and class feedback jointly set the per-load
  // request budget. Even a modest burst can spend one slot; stronger, healthier
  // classes may spend a second.
  int budget = 0;
  if (c.miss_burst >= 1) budget = 1;
  if (c.miss_burst >= 4 && c.useful_score >= 4 && c.bad_score < 10) budget = 2;
  if (c.bad_score >= 13 && budget > 1) budget = 1;

  for (int issued = 0; issued < budget; ++issued) {
    int best = -1;
    int best_score = -1;
    for (int i = 0; i < DELTAS_PER_CLASS; ++i) {
      const DeltaEntry& d = c.deltas[i];
      if (!d.valid || d.confidence < 2) continue;
      const int64_t target_signed = static_cast<int64_t>(line) + d.delta;
      if (target_signed < 0) continue;
      const uint64_t target = static_cast<uint64_t>(target_signed);
      if (target == line || line_is_resident(target) || find_request(target) >= 0)
        continue;
      const int score = static_cast<int>(d.confidence) * 4 -
                        static_cast<int>(d.delta < 0 ? -d.delta : d.delta) / 32;
      if (score > best_score) {
        best_score = score;
        best = i;
      }
    }
    if (best < 0) break;
    DeltaEntry& d = c.deltas[best];
    const int64_t target_signed = static_cast<int64_t>(line) + d.delta;
    if (target_signed < 0) break;
    const uint64_t target = static_cast<uint64_t>(target_signed);
    const bool high_confidence = d.confidence >= 5;
    const bool healthy = c.useful_score >= 6 && c.bad_score < 8;
    const int fill_l1 = (high_confidence && healthy && c.miss_burst >= 3) ? 1 : 0;
    if (!issue_prefetch(target, ci, fill_l1)) break;
    // Avoid repeatedly spending the same class slot on one dominant transition.
    if (d.confidence > 2) --d.confidence;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;
  const uint64_t line = addr >> 6;
  const int slot = set * WAYS + way;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    for (int w = 0; w < WAYS; ++w) {
      const int i = set * WAYS + w;
      if (resident_valid[i] && resident_lines[i] == old_line) {
        if (resident_prefetched[i] && !resident_used[i])
          penalize_unused_prefetch(old_line, resident_owner[i]);
        resident_valid[i] = 0;
        resident_prefetched[i] = 0;
        resident_used[i] = 0;
        break;
      }
    }
    const int old_request = find_request(old_line);
    if (old_request >= 0) requests[old_request].valid = 0;
  }

  int owner = -1;
  const int request = find_request(line);
  if (request >= 0) {
    owner = requests[request].owner;
    requests[request].valid = 0;
  }
  resident_lines[slot] = line;
  resident_valid[slot] = 1;
  resident_prefetched[slot] = prefetch ? 1 : 0;
  resident_owner[slot] = owner >= 0 ? static_cast<uint8_t>(owner) : 0;
  resident_used[slot] = 0;
}