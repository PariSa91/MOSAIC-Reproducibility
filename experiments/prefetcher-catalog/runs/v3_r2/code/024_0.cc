#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 6;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t NUM_CLASSES = 3;
constexpr uint32_t NUM_PAIRS = NUM_CLASSES * NUM_CLASSES;

constexpr uint8_t VALID = 1;
constexpr uint8_t RESIDENT = 2;
constexpr uint8_t EVICTED = 4;
constexpr uint8_t OUTSTANDING = 8;
constexpr uint8_t PREFETCHED = 16;

struct LineRecord {
  uint64_t line;
  uint32_t last_evict_fill;
  uint32_t last_touch;
  uint16_t interval[NUM_PAIRS];
  uint8_t confidence[NUM_PAIRS];
  uint8_t trust;
  uint8_t lead;
  uint8_t evict_class;
  uint8_t issue_pair;
  uint8_t flags;
};

LineRecord records[NUM_RECORDS];
uint32_t set_fill_count[NUM_SETS];
uint8_t pressure_sketch[NUM_SETS];
uint32_t demand_clock;
uint32_t scan_cursor;

uint32_t line_set(uint64_t line) {
  return static_cast<uint32_t>(line) & (NUM_SETS - 1);
}

uint8_t pressure_class() {
  uint32_t total = 0;
  uint32_t maximum = 0;
  uint32_t active = 0;
  for (uint32_t s = 0; s < NUM_SETS; ++s) {
    const uint32_t count = pressure_sketch[s];
    total += count;
    if (count > maximum) maximum = count;
    if (count >= 2) ++active;
  }
  if (total < 10) return 0;                 // quiet
  if (maximum * 4 >= total || active <= 8) return 1; // concentrated
  return 2;                                  // broad
}

LineRecord *find_record(uint64_t line) {
  const uint32_t base = line_set(line) * RECORDS_PER_SET;
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    LineRecord &r = records[base + i];
    if ((r.flags & VALID) && r.line == line) return &r;
  }
  return nullptr;
}

int replacement_score(const LineRecord &r) {
  if (!(r.flags & VALID)) return -1;
  int score = static_cast<int>(r.trust) * 3;
  if (r.flags & EVICTED) score += 12;
  if (r.flags & OUTSTANDING) score += 8;
  if (r.flags & RESIDENT) score += 2;
  for (uint32_t p = 0; p < NUM_PAIRS; ++p)
    score += static_cast<int>(r.confidence[p]) * 2;
  return score;
}

LineRecord &get_record(uint64_t line) {
  const uint32_t base = line_set(line) * RECORDS_PER_SET;
  LineRecord *victim = &records[base];
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    LineRecord &r = records[base + i];
    if ((r.flags & VALID) && r.line == line) return r;
    if (!(r.flags & VALID)) {
      victim = &r;
      break;
    }
    const uint32_t age = demand_clock - r.last_touch;
    const uint32_t victim_age = demand_clock - victim->last_touch;
    if (replacement_score(r) < replacement_score(*victim) ||
        (replacement_score(r) == replacement_score(*victim) && age > victim_age))
      victim = &r;
  }
  memset(victim, 0, sizeof(*victim));
  victim->line = line;
  victim->last_touch = demand_clock;
  victim->lead = 24;
  victim->flags = VALID;
  return *victim;
}

void decay_pressure_sketch() {
  for (uint32_t s = 0; s < NUM_SETS; ++s)
    pressure_sketch[s] = static_cast<uint8_t>(pressure_sketch[s] >> 1);
}

void train_return(LineRecord &r, uint32_t set, uint8_t return_class) {
  const uint32_t pair = static_cast<uint32_t>(r.evict_class) * NUM_CLASSES + return_class;
  const uint32_t elapsed = set_fill_count[set] - r.last_evict_fill;
  const uint16_t observed = static_cast<uint16_t>(
      std::max<uint32_t>(1, std::min<uint32_t>(65535, elapsed)));
  uint16_t &estimate = r.interval[pair];
  uint8_t &confidence = r.confidence[pair];

  if (estimate == 0) {
    estimate = observed;
    confidence = 1;
    if (r.trust == 0) r.trust = 1;
  } else {
    const uint32_t old = estimate;
    const uint32_t diff = observed > old ? observed - old : old - observed;
    const uint32_t tolerance = std::max<uint32_t>(2, old / 3);
    if (diff <= tolerance) {
      if (confidence < 7) ++confidence;
      if (r.trust < 7) ++r.trust;
      estimate = static_cast<uint16_t>((3 * old + observed + 2) / 4);
    } else {
      if (confidence > 0) --confidence;
      if (r.trust > 0) --r.trust;
      estimate = static_cast<uint16_t>((old + 3 * observed + 2) / 4);
    }
  }
}

void reward_useful(LineRecord &r) {
  if (r.trust < 7) ++r.trust;
  if (r.lead > 10) --r.lead;
}

void penalize_unused(LineRecord &r) {
  if (r.trust > 2) r.trust = static_cast<uint8_t>(r.trust - 2);
  else r.trust = 0;
  if (r.lead > 8) {
    const uint32_t next = static_cast<uint32_t>(r.lead) - 4;
    r.lead = static_cast<uint8_t>(next < 8 ? 8 : next);
  }
  if (r.issue_pair < NUM_PAIRS && r.confidence[r.issue_pair] > 0)
    --r.confidence[r.issue_pair];
}

void note_late(LineRecord &r) {
  const uint32_t next = static_cast<uint32_t>(r.lead) + 8;
  r.lead = static_cast<uint8_t>(next > 64 ? 64 : next);
}

bool already_present_or_pending(uint64_t line) {
  LineRecord *r = find_record(line);
  return r != nullptr && (r->flags & (RESIDENT | OUTSTANDING)) != 0;
}

void issue_return_candidate(uint8_t current_class) {
  bool found = false;
  LineRecord *best_record = nullptr;
  uint32_t best_remaining = 0;
  uint32_t best_pair = 0;

  for (uint32_t pass = 0; pass < NUM_SETS; ++pass) {
    const uint32_t set = (scan_cursor + pass) & (NUM_SETS - 1);
    const uint32_t base = set * RECORDS_PER_SET;
    for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
      LineRecord &r = records[base + i];
      if (!(r.flags & VALID) || !(r.flags & EVICTED) ||
          (r.flags & (RESIDENT | OUTSTANDING)) || r.trust == 0 ||
          already_present_or_pending(r.line))
        continue;

      const uint32_t pair = static_cast<uint32_t>(r.evict_class) * NUM_CLASSES + current_class;
      const uint32_t interval = r.interval[pair];
      if (interval == 0 || r.confidence[pair] < 2) continue;
      const uint32_t elapsed = set_fill_count[set] - r.last_evict_fill;
      if (elapsed >= interval) continue;
      const uint32_t remaining = interval - elapsed;
      if (remaining > r.lead) continue;
      if (!found || remaining < best_remaining ||
          (remaining == best_remaining && r.confidence[pair] >
                                            best_record->confidence[best_pair])) {
        found = true;
        best_record = &r;
        best_remaining = remaining;
        best_pair = pair;
      }
    }
  }
  scan_cursor = (scan_cursor + 8) & (NUM_SETS - 1);

  if (!found) return;
  if (prefetch_line(best_record->line << 6, 1) != 0) {
    best_record->flags |= OUTSTANDING;
    best_record->issue_pair = static_cast<uint8_t>(best_pair);
  }
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(pressure_sketch, 0, sizeof(pressure_sketch));
  demand_clock = 0;
  scan_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++demand_clock;
  if ((demand_clock & 31U) == 0) decay_pressure_sketch();

  const uint64_t line = addr >> 6;
  const uint32_t set = line_set(line);
  const uint8_t current_class = pressure_class();
  LineRecord *existing = find_record(line);
  if (existing != nullptr) {
    LineRecord &r = *existing;
    r.last_touch = demand_clock;
    if (r.flags & EVICTED) {
      train_return(r, set, current_class);
      r.flags &= static_cast<uint8_t>(~EVICTED);
    }
    if ((r.flags & OUTSTANDING) && !cache_hit) note_late(r);
    if (useful_prefetch) {
      reward_useful(r);
      r.flags &= static_cast<uint8_t>(~(PREFETCHED | OUTSTANDING));
    } else if (cache_hit) {
      r.flags &= static_cast<uint8_t>(~OUTSTANDING);
    }
    if (cache_hit) r.flags |= RESIDENT;
    else r.flags |= OUTSTANDING;
  }

  issue_return_candidate(current_class);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= static_cast<int>(NUM_SETS)) return;
  const uint32_t fill_set = static_cast<uint32_t>(set);
  ++set_fill_count[fill_set];
  if (pressure_sketch[fill_set] < 255) ++pressure_sketch[fill_set];

  if (evicted_addr != 0) {
    const uint64_t victim_line = evicted_addr >> 6;
    LineRecord &old = get_record(victim_line);
    if (old.flags & PREFETCHED) penalize_unused(old);
    old.last_evict_fill = set_fill_count[fill_set];
    old.last_touch = demand_clock;
    old.evict_class = pressure_class();
    old.flags = static_cast<uint8_t>((old.flags | EVICTED) &
        ~(RESIDENT | OUTSTANDING | PREFETCHED));
  }

  const uint64_t line = addr >> 6;
  LineRecord &incoming = get_record(line);
  incoming.last_touch = demand_clock;
  incoming.flags |= RESIDENT;
  incoming.flags &= static_cast<uint8_t>(~(EVICTED | OUTSTANDING | PREFETCHED));
  if (prefetch) incoming.flags |= PREFETCHED;
}