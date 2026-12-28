#include "pf_api.h"

#define SET_RETURN_LIMIT 6

namespace {
constexpr unsigned SET_COUNT = 64;
constexpr unsigned SHADOW_WAYS = 20;
constexpr unsigned MAX_TRACK_AGE = 32;
constexpr unsigned HIST_BINS = MAX_TRACK_AGE + 2; // distances 1..32 and overflow

struct ShadowEntry {
  uint64_t line;
  uint8_t age;
  uint8_t valid;
  uint8_t requested;
  uint8_t request_l1;
  uint8_t outcome_done;
  uint8_t request_bucket;
};

struct Evidence {
  uint8_t returns;
  uint8_t no_return;
  uint8_t good;
  uint8_t bad;
};

ShadowEntry shadow[SET_COUNT][SHADOW_WAYS];
Evidence evidence[SET_COUNT][HIST_BINS];

unsigned hist_bucket(unsigned distance) {
  return distance > MAX_TRACK_AGE ? MAX_TRACK_AGE + 1 : distance;
}

void add_evidence(unsigned set, unsigned bucket, int field) {
  if (set >= SET_COUNT || bucket >= HIST_BINS) return;
  Evidence& e = evidence[set][bucket];
  uint8_t* value = nullptr;
  switch (field) {
    case 0: value = &e.returns; break;
    case 1: value = &e.no_return; break;
    case 2: value = &e.good; break;
    default: value = &e.bad; break;
  }
  if (*value >= 15) {
    e.returns >>= 1;
    e.no_return >>= 1;
    e.good >>= 1;
    e.bad >>= 1;
  }
  if (*value < 15) ++*value;
}

int find_shadow(unsigned set, uint64_t line) {
  for (unsigned i = 0; i < SHADOW_WAYS; ++i)
    if (shadow[set][i].valid && shadow[set][i].line == line)
      return static_cast<int>(i);
  return -1;
}

void finish_request(ShadowEntry& e, unsigned set, bool good) {
  if (!e.requested || e.outcome_done) return;
  add_evidence(set, e.request_bucket, good ? 2 : 3);
  e.outcome_done = 1;
}

void expire_entry(unsigned set, ShadowEntry& e) {
  if (!e.valid) return;
  add_evidence(set, MAX_TRACK_AGE + 1, 1);
  if (e.requested && !e.outcome_done)
    finish_request(e, set, false);
  e.valid = 0;
}

void insert_evicted(unsigned set, uint64_t line) {
  int same = find_shadow(set, line);
  if (same >= 0) shadow[set][same].valid = 0;

  unsigned slot = SHADOW_WAYS;
  for (unsigned i = 0; i < SHADOW_WAYS; ++i) {
    if (!shadow[set][i].valid) { slot = i; break; }
  }
  if (slot == SHADOW_WAYS) {
    slot = 0;
    for (unsigned i = 1; i < SHADOW_WAYS; ++i)
      if (shadow[set][i].age > shadow[set][slot].age) slot = i;
    expire_entry(set, shadow[set][slot]);
  }

  ShadowEntry& e = shadow[set][slot];
  memset(&e, 0, sizeof(e));
  e.line = line;
  e.valid = 1;
}
}

void pf_init() {
  memset(shadow, 0, sizeof(shadow));
  memset(evidence, 0, sizeof(evidence));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  const unsigned set = static_cast<unsigned>(line & (SET_COUNT - 1));
  const int matched = find_shadow(set, line);

  // A return is measured in subsequent demand accesses to this set.
  if (matched >= 0) {
    ShadowEntry& e = shadow[set][matched];
    const unsigned distance = static_cast<unsigned>(e.age) + 1;
    const unsigned bucket = hist_bucket(distance);
    add_evidence(set, bucket, 0);
    if (e.requested) {
      const bool timely = e.request_l1 ? (useful_prefetch != 0) : true;
      finish_request(e, set, timely);
    }
    e.valid = 0;
  }

  // Advance set-local replacement distance and retire entries that did not return.
  for (unsigned i = 0; i < SHADOW_WAYS; ++i) {
    ShadowEntry& e = shadow[set][i];
    if (!e.valid || static_cast<int>(i) == matched) continue;
    if (e.age < 255) ++e.age;
    if (e.age >= MAX_TRACK_AGE) expire_entry(set, e);
  }

  // Consider only known evicted lines whose learned return bucket is close ahead.
  int best_slot = -1;
  unsigned best_remaining = SET_RETURN_LIMIT + 1;
  int best_score = -1;
  unsigned best_bucket = 0;

  for (unsigned i = 0; i < SHADOW_WAYS; ++i) {
    ShadowEntry& candidate = shadow[set][i];
    if (!candidate.valid || candidate.requested) continue;

    for (unsigned distance = static_cast<unsigned>(candidate.age) + 1;
         distance <= MAX_TRACK_AGE; ++distance) {
      const unsigned remaining = distance - candidate.age;
      if (remaining > SET_RETURN_LIMIT) break;

      const unsigned bucket = hist_bucket(distance);
      const Evidence& ev = evidence[set][bucket];
      if (ev.returns < 2) continue;
      // A few poor outcomes can close admission for this distance class.
      if (ev.bad >= static_cast<unsigned>(ev.good) + 2) continue;
      const int score = static_cast<int>(ev.returns) * 4 -
                        static_cast<int>(ev.no_return) -
                        static_cast<int>(ev.bad) * 2;
      if (score <= 0) continue;
      if (remaining < best_remaining ||
          (remaining == best_remaining && score > best_score)) {
        best_slot = static_cast<int>(i);
        best_remaining = remaining;
        best_score = score;
        best_bucket = bucket;
      }
      break; // Use the nearest supported return bucket for this candidate.
    }
  }

  if (best_slot >= 0) {
    ShadowEntry& candidate = shadow[set][best_slot];
    const bool fill_l1 = best_remaining <= 2;
    if (prefetch_line(candidate.line << 6, fill_l1 ? 1 : 0) != 0) {
      candidate.requested = 1;
      candidate.request_l1 = fill_l1 ? 1 : 0;
      candidate.request_bucket = static_cast<uint8_t>(best_bucket);
      candidate.outcome_done = 0;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  const uint64_t line = addr >> 6;
  const unsigned line_set = static_cast<unsigned>(line & (SET_COUNT - 1));

  // Record delivery of an L1 prefetch so a later eviction can count as unused.
  if (prefetch) {
    const int slot = find_shadow(line_set, line);
    if (slot >= 0 && shadow[line_set][slot].requested)
      shadow[line_set][slot].request_l1 = 1;
  }

  if (evicted_addr != 0) {
    const uint64_t victim_line = evicted_addr >> 6;
    const unsigned victim_set = static_cast<unsigned>(victim_line & (SET_COUNT - 1));
    const int old = find_shadow(victim_set, victim_line);
    if (old >= 0 && shadow[victim_set][old].requested)
      finish_request(shadow[victim_set][old], victim_set, false);
    insert_evicted(victim_set, victim_line);
  }
}