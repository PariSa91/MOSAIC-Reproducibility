#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 16;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t WAYS = 12;

// flags: valid, resident, waiting for re-entry, request outstanding,
// prefetched into L1 and not yet known useful, request was L2-only.
constexpr uint8_t VALID = 1;
constexpr uint8_t RESIDENT = 2;
constexpr uint8_t WAITING = 4;
constexpr uint8_t OUTSTANDING = 8;
constexpr uint8_t PREFETCHED = 16;
constexpr uint8_t L2_ONLY = 32;

struct ReturnRecord {
  uint64_t tag_plus_one;
  uint32_t last_evict_demand;
  uint16_t interval;
  uint8_t confidence;
  uint8_t flags;
};
static_assert(sizeof(ReturnRecord) == 16, "record layout");

struct ResidentEntry {
  uint64_t line;
  uint8_t age;     // 0 is MRU, larger values are older
  uint8_t valid;
};

ReturnRecord records[NUM_RECORDS];
uint32_t demand_clock[NUM_SETS];
uint16_t miss_rate_q8[NUM_SETS];
uint8_t lead[NUM_SETS];
uint8_t placement_threshold[NUM_SETS];
ResidentEntry resident[NUM_SETS][WAYS];
uint32_t refusal_cooldown;
uint32_t refusal_streak;

uint64_t mix(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

uint32_t record_index(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  return set * RECORDS_PER_SET +
         (static_cast<uint32_t>(mix(line >> 6)) & (RECORDS_PER_SET - 1));
}

ReturnRecord *find_record(uint64_t line) {
  ReturnRecord &r = records[record_index(line)];
  if ((r.flags & VALID) && r.tag_plus_one == line + 1) return &r;
  return nullptr;
}

ReturnRecord &get_record(uint64_t line) {
  ReturnRecord &r = records[record_index(line)];
  if (!(r.flags & VALID) || r.tag_plus_one != line + 1) {
    memset(&r, 0, sizeof(r));
    r.tag_plus_one = line + 1;
    r.flags = VALID;
  }
  return r;
}

void touch_resident(uint32_t set, uint64_t line) {
  int found = -1;
  uint8_t old_age = 0;
  for (uint32_t w = 0; w < WAYS; ++w) {
    if (resident[set][w].valid && resident[set][w].line == line) {
      found = static_cast<int>(w);
      old_age = resident[set][w].age;
      break;
    }
  }
  if (found < 0) return;
  for (uint32_t w = 0; w < WAYS; ++w) {
    if (static_cast<int>(w) != found && resident[set][w].valid &&
        resident[set][w].age < old_age)
      ++resident[set][w].age;
  }
  resident[set][found].age = 0;
}

void remove_resident(uint32_t set, uint64_t line) {
  for (uint32_t w = 0; w < WAYS; ++w) {
    if (resident[set][w].valid && resident[set][w].line == line) {
      resident[set][w].valid = 0;
      return;
    }
  }
}

void install_resident(uint32_t set, uint64_t line) {
  int slot = -1;
  for (uint32_t w = 0; w < WAYS; ++w) {
    if (resident[set][w].valid && resident[set][w].line == line) {
      slot = static_cast<int>(w);
      break;
    }
    if (!resident[set][w].valid && slot < 0) slot = static_cast<int>(w);
  }
  if (slot < 0) {
    uint8_t oldest = 0;
    for (uint32_t w = 0; w < WAYS; ++w) {
      if (resident[set][w].age >= oldest) {
        oldest = resident[set][w].age;
        slot = static_cast<int>(w);
      }
    }
  }
  for (uint32_t w = 0; w < WAYS; ++w) {
    if (resident[set][w].valid && static_cast<int>(w) != slot &&
        resident[set][w].age < WAYS - 1)
      ++resident[set][w].age;
  }
  resident[set][slot].line = line;
  resident[set][slot].age = 0;
  resident[set][slot].valid = 1;
}

uint32_t resident_count(uint32_t set) {
  uint32_t count = 0;
  for (uint32_t w = 0; w < WAYS; ++w) count += resident[set][w].valid != 0;
  return count;
}

void train_return(ReturnRecord &r, uint32_t set) {
  const uint32_t elapsed = demand_clock[set] - r.last_evict_demand;
  const uint32_t observed = std::max<uint32_t>(1, std::min<uint32_t>(65535, elapsed));
  if (r.interval == 0) {
    r.interval = static_cast<uint16_t>(observed);
    r.confidence = 1;
  } else {
    const uint32_t old = r.interval;
    const uint32_t diff = observed > old ? observed - old : old - observed;
    const uint32_t tolerance = std::max<uint32_t>(2, old / 3);
    if (diff <= tolerance) {
      if (r.confidence < 3) ++r.confidence;
      r.interval = static_cast<uint16_t>((3 * old + observed + 2) / 4);
    } else {
      if (r.confidence > 0) --r.confidence;
      r.interval = static_cast<uint16_t>((old + 3 * observed + 2) / 4);
    }
  }
  r.flags &= static_cast<uint8_t>(~WAITING);
}

struct Candidate {
  ReturnRecord *record;
  uint64_t line;
  uint32_t set;
  uint32_t remaining;
};

bool find_candidate(Candidate &best) {
  bool found = false;
  for (uint32_t i = 0; i < NUM_RECORDS; ++i) {
    ReturnRecord &r = records[i];
    if (!(r.flags & VALID) || !(r.flags & WAITING) ||
        (r.flags & (RESIDENT | OUTSTANDING)) || r.interval == 0 ||
        r.confidence < 2)
      continue;

    const uint64_t line = r.tag_plus_one - 1;
    const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
    const uint32_t elapsed = demand_clock[set] - r.last_evict_demand;
    if (elapsed >= r.interval) continue;
    const uint32_t remaining = r.interval - elapsed;
    if (remaining > lead[set]) continue;
    if (!found || remaining < best.remaining) {
      best = {&r, line, set, remaining};
      found = true;
    }
  }
  return found;
}

// Estimate how many replacements will occur before the predicted re-entry.
// The recency model supplies current occupancy; misses first consume any
// unoccupied ways, then represent likely LRU churn.
uint32_t predicted_churn(uint32_t set, uint32_t remaining) {
  const uint32_t rate = miss_rate_q8[set];
  const uint32_t expected_misses = (remaining * rate + 255) >> 8;
  const uint32_t occupied = resident_count(set);
  const uint32_t spare_after_prefetch = occupied < WAYS ? WAYS - occupied - 1 : 0;
  return expected_misses > spare_after_prefetch
             ? expected_misses - spare_after_prefetch
             : 0;
}

bool issue_candidate(Candidate &c) {
  if (refusal_cooldown != 0) return false;
  const uint32_t churn = predicted_churn(c.set, c.remaining);
  const bool to_l1 = churn <= placement_threshold[c.set];
  const int accepted = prefetch_line(c.line << 6, to_l1 ? 1 : 0);
  if (accepted == 0) {
    if (refusal_streak < 8) ++refusal_streak;
    refusal_cooldown = 1u << std::min<uint32_t>(refusal_streak, 4);
    return false;
  }
  if (refusal_streak > 0) --refusal_streak;
  c.record->flags |= OUTSTANDING;
  if (!to_l1) c.record->flags |= L2_ONLY;
  else c.record->flags &= static_cast<uint8_t>(~L2_ONLY);
  return true;
}

void note_useful(uint32_t set) {
  if (lead[set] > 2) --lead[set];
  if (placement_threshold[set] < 10) ++placement_threshold[set];
}

void note_late(uint32_t set) {
  if (lead[set] < 32) {
    const uint32_t next = lead[set] + 2;
    lead[set] = static_cast<uint8_t>(next > 32 ? 32 : next);
  }
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(demand_clock, 0, sizeof(demand_clock));
  memset(resident, 0, sizeof(resident));
  for (uint32_t s = 0; s < NUM_SETS; ++s) {
    miss_rate_q8[s] = 128; // initial estimate: one miss per two demand accesses
    lead[s] = 8;
    placement_threshold[s] = 5;
  }
  refusal_cooldown = 0;
  refusal_streak = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  if (refusal_cooldown != 0) --refusal_cooldown;

  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  ++demand_clock[set];
  const uint32_t sample = cache_hit ? 0 : 256;
  miss_rate_q8[set] = static_cast<uint16_t>((7u * miss_rate_q8[set] + sample + 4) / 8);
  if (cache_hit) touch_resident(set, line);

  ReturnRecord *r = find_record(line);
  if (r != nullptr) {
    if (r->flags & WAITING) train_return(*r, set);
    if ((r->flags & OUTSTANDING) && !cache_hit) note_late(set);
    if (r->flags & OUTSTANDING)
      r->flags &= static_cast<uint8_t>(~(OUTSTANDING | L2_ONLY));
    if (useful_prefetch && (r->flags & PREFETCHED)) {
      note_useful(set);
      r->flags &= static_cast<uint8_t>(~PREFETCHED);
    }
    if (cache_hit) r->flags |= RESIDENT;
  }

  Candidate candidate;
  if (find_candidate(candidate)) issue_candidate(candidate);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= static_cast<int>(NUM_SETS)) return;
  const uint32_t fill_set = static_cast<uint32_t>(set);

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    ReturnRecord &old = get_record(evicted_line);
    if (old.flags & PREFETCHED) {
      if (placement_threshold[fill_set] > 1) --placement_threshold[fill_set];
      old.flags &= static_cast<uint8_t>(~PREFETCHED);
    }
    old.last_evict_demand = demand_clock[fill_set];
    old.flags = static_cast<uint8_t>((old.flags | WAITING) & ~(RESIDENT | OUTSTANDING | L2_ONLY));
    remove_resident(fill_set, evicted_line);
  }

  const uint64_t line = addr >> 6;
  ReturnRecord &incoming = get_record(line);
  incoming.flags = static_cast<uint8_t>((incoming.flags | RESIDENT) &
                                        ~(WAITING | OUTSTANDING | L2_ONLY | PREFETCHED));
  if (prefetch) incoming.flags |= PREFETCHED;
  install_resident(fill_set, line);
}