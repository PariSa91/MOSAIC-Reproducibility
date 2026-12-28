#include "pf_api.h"

namespace {
static const int SETS = 64;
static const int PAIRS_PER_SET = 8;
static const int WAYS = 12;
static const int REQUEST_ENTRIES = 512;
static const uint32_t RETURN_WINDOW = 12;
static const uint32_t FAST_WINDOW = 3;
static const uint32_t RECORD_LIFETIME = 256;
static const uint32_t REQUEST_LIFETIME = 128;

struct PairRecord {
  uint64_t aggressor;
  uint64_t victim;
  uint32_t last_seen_epoch;
  uint32_t eviction_epoch;
  uint32_t last_touch;
  uint8_t successes;
  uint8_t failures;
  uint8_t fast_successes;
  uint8_t valid;
  uint8_t awaiting_return;
  uint8_t victim_absent;
};

struct RequestRecord {
  uint64_t line;
  uint32_t tick;
  uint8_t valid;
};

struct WayRecord {
  uint64_t line;
  uint8_t valid;
  uint8_t prefetched;
};

PairRecord pairs[SETS][PAIRS_PER_SET];
RequestRecord requests[REQUEST_ENTRIES];
WayRecord ways[SETS][WAYS];
uint32_t set_epoch[SETS];
uint32_t clock_tick;

uint32_t age(uint32_t now, uint32_t then) {
  return now - then;
}

void add_failure(PairRecord& r) {
  if (r.failures < 7) ++r.failures;
}

void penalize_unused_victim(unsigned set, uint64_t line) {
  for (int i = 0; i < PAIRS_PER_SET; ++i) {
    PairRecord& r = pairs[set][i];
    if (r.valid && r.victim == line) add_failure(r);
  }
}

int find_pair(unsigned set, uint64_t aggressor, uint64_t victim) {
  for (int i = 0; i < PAIRS_PER_SET; ++i) {
    PairRecord& r = pairs[set][i];
    if (r.valid && r.aggressor == aggressor && r.victim == victim) return i;
  }
  return -1;
}

int allocate_pair(unsigned set, uint64_t aggressor, uint64_t victim) {
  int slot = find_pair(set, aggressor, victim);
  if (slot >= 0) return slot;

  slot = 0;
  for (int i = 0; i < PAIRS_PER_SET; ++i) {
    if (!pairs[set][i].valid) return i;
    if (pairs[set][i].last_touch < pairs[set][slot].last_touch) slot = i;
  }
  memset(&pairs[set][slot], 0, sizeof(PairRecord));
  pairs[set][slot].valid = 1;
  pairs[set][slot].aggressor = aggressor;
  pairs[set][slot].victim = victim;
  return slot;
}

int request_slot(uint64_t line) {
  return static_cast<int>((line ^ (line >> 9) ^ (line >> 19)) & (REQUEST_ENTRIES - 1));
}

bool request_is_recent(uint64_t line) {
  RequestRecord& r = requests[request_slot(line)];
  return r.valid && r.line == line && age(clock_tick, r.tick) < REQUEST_LIFETIME;
}

void remember_request(uint64_t line) {
  RequestRecord& r = requests[request_slot(line)];
  r.line = line;
  r.tick = clock_tick;
  r.valid = 1;
}

void clear_request(uint64_t line) {
  RequestRecord& r = requests[request_slot(line)];
  if (r.valid && r.line == line) r.valid = 0;
}

void observe_demand(unsigned set, uint64_t line) {
  clear_request(line);
  for (int i = 0; i < PAIRS_PER_SET; ++i) {
    PairRecord& r = pairs[set][i];
    if (!r.valid || r.victim != line) continue;

    r.victim_absent = 0;
    r.last_touch = clock_tick;
    if (!r.awaiting_return) continue;

    const uint32_t delay = age(set_epoch[set], r.eviction_epoch);
    r.awaiting_return = 0;
    if (delay <= RETURN_WINDOW) {
      if (r.successes < 7) ++r.successes;
      if (delay <= FAST_WINDOW && r.fast_successes < 7) ++r.fast_successes;
      if (r.failures > 0) --r.failures;
    } else {
      add_failure(r);
    }
  }
}

void punish_returned_line(unsigned set, uint64_t line) {
  for (int i = 0; i < PAIRS_PER_SET; ++i) {
    PairRecord& r = pairs[set][i];
    if (!r.valid || r.victim != line) continue;
    r.victim_absent = 0;
    r.last_touch = clock_tick;
  }
}
}

void pf_init() {
  memset(pairs, 0, sizeof(pairs));
  memset(requests, 0, sizeof(requests));
  memset(ways, 0, sizeof(ways));
  memset(set_epoch, 0, sizeof(set_epoch));
  clock_tick = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  ++clock_tick;

  const uint64_t line = addr >> 6;
  const unsigned set = static_cast<unsigned>(line & (SETS - 1));
  observe_demand(set, line);

  if (useful_prefetch) {
    for (int w = 0; w < WAYS; ++w) {
      WayRecord& wr = ways[set][w];
      if (wr.valid && wr.line == line) wr.prefetched = 0;
    }
  }

  int best = -1;
  int best_score = -1;
  for (int i = 0; i < PAIRS_PER_SET; ++i) {
    PairRecord& r = pairs[set][i];
    if (!r.valid || !r.victim_absent) continue;
    if (age(set_epoch[set], r.last_seen_epoch) > RECORD_LIFETIME) continue;
    if (r.successes == 0 || r.successes <= r.failures) continue;

    const int score = 4 * static_cast<int>(r.successes) +
                      2 * static_cast<int>(r.fast_successes) -
                      3 * static_cast<int>(r.failures);
    if (score > best_score ||
        (score == best_score && r.last_touch > pairs[set][best].last_touch)) {
      best = i;
      best_score = score;
    }
  }

  if (best >= 0) {
    PairRecord& r = pairs[set][best];
    const uint64_t target = r.victim;
    if (!request_is_recent(target)) {
      const bool strong_fast_evidence = r.fast_successes >= 2 &&
                                        r.fast_successes > r.failures;
      const int fill_l1 = strong_fast_evidence ? 1 : 0;
      if (prefetch_line(target << 6, fill_l1) != 0) {
        remember_request(target);
        r.last_touch = clock_tick;
      }
    }
  }
}

void pf_fill(uint64_t addr, int set_arg, int way_arg, int prefetch, uint64_t evicted_addr) {
  ++clock_tick;
  const uint64_t line = addr >> 6;
  const unsigned set = static_cast<unsigned>(line & (SETS - 1));
  if (set_arg >= 0 && set_arg < SETS) {
    // The address-derived set is authoritative; set_arg is retained for interface validation.
    (void)set_arg;
  }
  ++set_epoch[set];

  for (int i = 0; i < PAIRS_PER_SET; ++i) {
    PairRecord& r = pairs[set][i];
    if (!r.valid) continue;
    if (r.awaiting_return && age(set_epoch[set], r.eviction_epoch) > RETURN_WINDOW) {
      r.awaiting_return = 0;
      add_failure(r);
    }
    if (r.victim == line) {
      r.victim_absent = 0;
      r.last_touch = clock_tick;
    }
  }
  clear_request(line);

  bool evicted_prefetch = false;
  if (way_arg >= 0 && way_arg < WAYS) {
    WayRecord& old = ways[set][way_arg];
    if (evicted_addr != 0 && old.valid && old.line == (evicted_addr >> 6) && old.prefetched)
      evicted_prefetch = true;
    old.line = line;
    old.valid = 1;
    old.prefetched = prefetch ? 1 : 0;
  }

  if (evicted_addr != 0) {
    const uint64_t victim = evicted_addr >> 6;
    if (evicted_prefetch) penalize_unused_victim(set, victim);

    // Do not learn a conflict pair from an eviction caused by one of our own unused L1 prefetches.
    if (!prefetch && !evicted_prefetch) {
      const int slot = allocate_pair(set, line, victim);
      PairRecord& r = pairs[set][slot];
      if (r.awaiting_return) add_failure(r);
      r.last_seen_epoch = set_epoch[set];
      r.eviction_epoch = set_epoch[set];
      r.last_touch = clock_tick;
      r.awaiting_return = 1;
      r.victim_absent = 1;
    }
  } else if (way_arg >= 0 && way_arg < WAYS) {
    // A replacement may not have supplied a meaningful evicted identity.
    ways[set][way_arg].line = line;
  }
}