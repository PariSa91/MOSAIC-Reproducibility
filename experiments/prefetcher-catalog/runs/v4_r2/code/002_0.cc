#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int CANDIDATES_PER_SET = 12;
static const uint32_t HAZARD_LEAD = 8;

struct Candidate {
  uint64_t line;
  uint32_t evict_pressure;
  uint32_t last_seen;
  uint32_t mean_distance;
  uint16_t deviation;
  uint8_t samples;
  uint8_t useful;
  uint8_t unused;
  bool valid;
  bool active;
  bool requested;
  bool prefetched;
  bool used;
};

struct SetState {
  uint32_t pressure;
  uint8_t distance_bins[6];
  Candidate candidate[CANDIDATES_PER_SET];
};

SetState sets[NUM_SETS];

int find_candidate(int set, uint64_t line) {
  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    Candidate &c = sets[set].candidate[i];
    if (c.valid && c.line == line)
      return i;
  }
  return -1;
}

int distance_bin(uint32_t distance) {
  if (distance <= 2) return 0;
  if (distance <= 4) return 1;
  if (distance <= 8) return 2;
  if (distance <= 16) return 3;
  if (distance <= 32) return 4;
  return 5;
}

int allocate_candidate(int set, uint64_t line) {
  int found = find_candidate(set, line);
  if (found >= 0)
    return found;

  int choice = -1;
  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    if (!sets[set].candidate[i].valid) {
      choice = i;
      break;
    }
  }

  if (choice < 0) {
    // Prefer recycling an inactive profile; otherwise discard the stalest entry.
    uint32_t greatest_age = 0;
    for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
      Candidate &c = sets[set].candidate[i];
      uint32_t age = sets[set].pressure - c.last_seen;
      if (!c.active && (choice < 0 || age > greatest_age)) {
        choice = i;
        greatest_age = age;
      }
    }
    if (choice < 0) {
      choice = 0;
      greatest_age = sets[set].pressure - sets[set].candidate[0].last_seen;
      for (int i = 1; i < CANDIDATES_PER_SET; ++i) {
        uint32_t age = sets[set].pressure - sets[set].candidate[i].last_seen;
        if (age > greatest_age) {
          choice = i;
          greatest_age = age;
        }
      }
    }
  }

  Candidate &c = sets[set].candidate[choice];
  memset(&c, 0, sizeof(c));
  c.valid = true;
  c.line = line;
  return choice;
}

void record_reuse(int set, Candidate &c, uint32_t distance) {
  if (distance == 0)
    distance = 1;
  if (distance > 1000000)
    distance = 1000000;

  SetState &s = sets[set];
  uint8_t &bin = s.distance_bins[distance_bin(distance)];
  if (bin != 255)
    ++bin;

  if (c.samples == 0) {
    c.mean_distance = distance;
    c.deviation = 0;
    c.samples = 1;
  } else {
    int32_t delta = static_cast<int32_t>(distance) -
                    static_cast<int32_t>(c.mean_distance);
    int32_t next_mean = static_cast<int32_t>(c.mean_distance) + delta / 4;
    if (next_mean < 1) next_mean = 1;
    c.mean_distance = static_cast<uint32_t>(next_mean);

    uint32_t abs_delta = static_cast<uint32_t>(delta < 0 ? -delta : delta);
    int32_t dev_delta = static_cast<int32_t>(abs_delta) - c.deviation;
    int32_t next_dev = static_cast<int32_t>(c.deviation) + dev_delta / 4;
    if (next_dev < 0) next_dev = 0;
    if (next_dev > 65535) next_dev = 65535;
    c.deviation = static_cast<uint16_t>(next_dev);
    if (c.samples < 15)
      ++c.samples;
  }
}

void account_eviction(int set, uint64_t evicted_line) {
  int index = find_candidate(set, evicted_line);
  if (index >= 0) {
    Candidate &old = sets[set].candidate[index];
    if (old.prefetched && !old.used && old.unused != 255)
      ++old.unused;
  }

  int slot = allocate_candidate(set, evicted_line);
  Candidate &c = sets[set].candidate[slot];
  c.active = true;
  c.requested = false;
  c.evict_pressure = sets[set].pressure;
  c.last_seen = sets[set].pressure;
}

void consider_prefetch(int set) {
  SetState &s = sets[set];
  int best = -1;
  uint64_t best_score = 0;

  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    Candidate &c = s.candidate[i];
    if (!c.valid || !c.active || c.requested || c.samples < 2)
      continue;
    if (c.unused >= 3 && c.unused > c.useful)
      continue;

    uint32_t age = s.pressure - c.evict_pressure;
    uint32_t expected = c.mean_distance;
    if (expected == 0)
      continue;

    uint32_t lead = expected / 3;
    if (lead == 0) lead = 1;
    if (lead > HAZARD_LEAD) lead = HAZARD_LEAD;
    uint32_t lower = expected > lead ? expected - lead : 1;
    uint32_t upper = expected + lead;
    if (age < lower || age > upper)
      continue;

    int bin = distance_bin(expected);
    uint32_t shared_support = 2u + s.distance_bins[bin];
    uint32_t timing_error = age > expected ? age - expected : expected - age;
    uint32_t score = (static_cast<uint32_t>(c.samples) * shared_support * 256u) /
                     ((1u + c.deviation) * (1u + timing_error));
    if (c.unused > c.useful)
      score /= 2;
    if (score > best_score) {
      best_score = score;
      best = i;
    }
  }

  if (best >= 0) {
    Candidate &c = s.candidate[best];
    if (prefetch_line(c.line << 6, 1) != 0)
      c.requested = true;
  }
}
} // namespace

void pf_init() {
  memset(sets, 0, sizeof(sets));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;

  uint64_t line = addr >> 6;
  int set = static_cast<int>(line & (NUM_SETS - 1));
  SetState &s = sets[set];
  ++s.pressure;

  int index = find_candidate(set, line);
  if (index >= 0) {
    Candidate &c = s.candidate[index];
    if (useful_prefetch && c.prefetched) {
      c.used = true;
      if (c.useful != 255)
        ++c.useful;
    }
    if (c.active) {
      uint32_t distance = s.pressure - c.evict_pressure;
      record_reuse(set, c, distance);
      c.active = false;
      c.requested = false;
      c.last_seen = s.pressure;
    }
  }

  // Evaluate the set-local reuse hazard on every load, independently of load PC.
  consider_prefetch(set);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= NUM_SETS)
    set = static_cast<int>((addr >> 6) & (NUM_SETS - 1));
  SetState &s = sets[set];
  ++s.pressure;

  uint64_t line = addr >> 6;
  int inserted = allocate_candidate(set, line);
  Candidate &in = s.candidate[inserted];
  in.active = false;
  in.requested = false;
  in.prefetched = (prefetch != 0);
  in.used = false;
  in.last_seen = s.pressure;

  if (evicted_addr != 0)
    account_eviction(set, evicted_addr >> 6);
}