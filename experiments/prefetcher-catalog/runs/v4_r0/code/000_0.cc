#include "pf_api.h"

#define RESURRECTION_INITIAL_LEAD 6

namespace {
constexpr int TABLE_SETS = 128;
constexpr int TABLE_WAYS = 4;
constexpr int TABLE_SIZE = TABLE_SETS * TABLE_WAYS;
constexpr uint64_t OUTSTANDING_TIMEOUT = 64;
constexpr uint64_t RECENT_ISSUE_COOLDOWN = 16;
constexpr int MAX_LEAD = 32;

struct VictimEntry {
  uint64_t line;
  uint64_t last_touch;
  uint64_t last_evict;
  uint64_t interval;
  uint64_t issue_event;
  uint64_t fill_event;
  uint64_t last_issue;
  uint8_t confidence;
  bool valid;
  bool evicted;
  bool outstanding;
  bool prefetched;
  bool issued_this_evict;
  bool expired;
};

VictimEntry victims[TABLE_SIZE];
uint8_t set_pressure[64];
uint64_t event_count;
int lead_events;
uint64_t arrival_ewma;

uint32_t hash_set(uint64_t line) {
  line ^= line >> 17;
  line *= UINT64_C(0xed5ad4bb);
  line ^= line >> 11;
  return static_cast<uint32_t>(line) & (TABLE_SETS - 1);
}

VictimEntry* find_entry(uint64_t line) {
  const uint32_t base = hash_set(line) * TABLE_WAYS;
  for (int way = 0; way < TABLE_WAYS; ++way) {
    VictimEntry& e = victims[base + way];
    if (e.valid && e.line == line)
      return &e;
  }
  return nullptr;
}

VictimEntry* get_or_allocate(uint64_t line) {
  const uint32_t base = hash_set(line) * TABLE_WAYS;
  VictimEntry* oldest = &victims[base];
  for (int way = 0; way < TABLE_WAYS; ++way) {
    VictimEntry& e = victims[base + way];
    if (e.valid && e.line == line)
      return &e;
    if (!e.valid)
      return &e;
    if (e.last_touch < oldest->last_touch)
      oldest = &e;
  }

  *oldest = VictimEntry{};
  oldest->valid = true;
  oldest->line = line;
  oldest->last_touch = event_count;
  return oldest;
}

int clamp_lead(int value) {
  if (value < 1)
    return 1;
  if (value > MAX_LEAD)
    return MAX_LEAD;
  return value;
}

void learn_late_prefetch() {
  const int step = static_cast<int>(std::min<uint64_t>(4, std::max<uint64_t>(1, arrival_ewma)));
  lead_events = clamp_lead(lead_events + step);
}

void update_pressure(int set) {
  for (int i = 0; i < 64; ++i) {
    if (set_pressure[i] != 0)
      --set_pressure[i];
  }
  if (set_pressure[set] < 15)
    ++set_pressure[set];
}

void record_eviction(uint64_t line) {
  VictimEntry* e = get_or_allocate(line);
  if (e->prefetched) {
    // A prefetched line evicted without a recorded useful demand is evidence
    // against predicting this victim too aggressively.
    if (e->confidence != 0)
      --e->confidence;
  }
  e->evicted = true;
  e->last_evict = event_count;
  e->last_touch = event_count;
  e->outstanding = false;
  e->prefetched = false;
  e->issued_this_evict = false;
  e->expired = false;
}

void record_fill(uint64_t line, bool prefetch) {
  VictimEntry* e = find_entry(line);
  if (e == nullptr)
    return;

  e->last_touch = event_count;
  e->evicted = false;
  if (prefetch) {
    if (e->outstanding && event_count >= e->issue_event) {
      const uint64_t observed = event_count - e->issue_event;
      arrival_ewma = (arrival_ewma * 3 + observed + 1) / 4;
      // A fill observed only after several demand events implies that the
      // request should generally be launched farther ahead.
      if (observed > static_cast<uint64_t>(lead_events))
        lead_events = clamp_lead(static_cast<int>(std::min<uint64_t>(MAX_LEAD, observed)));
    }
    e->outstanding = false;
    e->prefetched = true;
    e->fill_event = event_count;
  } else {
    e->outstanding = false;
    e->prefetched = false;
  }
}
} // namespace

void pf_init() {
  memset(victims, 0, sizeof(victims));
  memset(set_pressure, 0, sizeof(set_pressure));
  event_count = 0;
  lead_events = clamp_lead(RESURRECTION_INITIAL_LEAD);
  arrival_ewma = 1;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++event_count;
  const uint64_t line = addr >> 6;

  VictimEntry* demanded = find_entry(line);
  if (demanded != nullptr) {
    demanded->last_touch = event_count;

    if (demanded->outstanding) {
      // The demand arrived before the request was observed filling the L1D.
      if (!cache_hit)
        learn_late_prefetch();
      demanded->outstanding = false;
    }

    if (demanded->prefetched) {
      if (useful_prefetch) {
        const uint64_t slack = event_count >= demanded->fill_event
                                  ? event_count - demanded->fill_event
                                  : 0;
        if (slack <= 1)
          lead_events = clamp_lead(lead_events + 1);
        else if (slack >= 8)
          lead_events = clamp_lead(lead_events - 1);
      }
      demanded->prefetched = false;
    }

    if (demanded->evicted) {
      if (!cache_hit) {
        const uint64_t elapsed = event_count >= demanded->last_evict
                                     ? event_count - demanded->last_evict
                                     : 1;
        if (demanded->interval == 0) {
          demanded->interval = elapsed;
        } else {
          demanded->interval = (demanded->interval * 3 + elapsed + 2) / 4;
        }
        if (demanded->confidence < 7)
          ++demanded->confidence;
      }
      demanded->evicted = false;
      demanded->outstanding = false;
      demanded->expired = false;
    }
  }

  // Expire old generations once, rather than repeatedly penalizing them.
  for (int i = 0; i < TABLE_SIZE; ++i) {
    VictimEntry& e = victims[i];
    if (!e.valid)
      continue;
    if (e.outstanding && event_count - e.issue_event > OUTSTANDING_TIMEOUT)
      e.outstanding = false;
    if (e.evicted && !e.expired && e.interval != 0 && e.confidence != 0 &&
        event_count - e.last_evict > e.interval + 8) {
      --e.confidence;
      e.expired = true;
    }
  }

  VictimEntry* best = nullptr;
  uint64_t best_distance = UINT64_MAX;
  for (int i = 0; i < TABLE_SIZE; ++i) {
    VictimEntry& e = victims[i];
    if (!e.valid || !e.evicted || e.confidence < 2 || e.interval < 2 ||
        e.outstanding || e.issued_this_evict ||
        event_count - e.last_issue < RECENT_ISSUE_COOLDOWN)
      continue;

    const uint64_t age = event_count >= e.last_evict ? event_count - e.last_evict : 0;
    const uint64_t target = e.interval > static_cast<uint64_t>(lead_events)
                                ? e.interval - static_cast<uint64_t>(lead_events)
                                : 1;
    // A small tolerance accommodates the coarse load-event latency proxy.
    const uint64_t low = target > 2 ? target - 2 : 1;
    const uint64_t high = target + 3;
    if (age < low || age > high)
      continue;

    const uint64_t distance = age > target ? age - target : target - age;
    if (best == nullptr || e.confidence > best->confidence ||
        (e.confidence == best->confidence && distance < best_distance)) {
      best = &e;
      best_distance = distance;
    }
  }

  if (best != nullptr) {
    const int destination_set = static_cast<int>(best->line & 63);
    const int fill_l1 = set_pressure[destination_set] > 6 ? 0 : 1;
    if (prefetch_line(best->line << 6, fill_l1) != 0) {
      best->outstanding = true;
      best->issue_event = event_count;
      best->last_issue = event_count;
      best->issued_this_evict = true;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set >= 0 && set < 64)
    update_pressure(set);

  // The displaced line is the identity-bearing training signal.
  if (evicted_addr != 0)
    record_eviction(evicted_addr >> 6);

  record_fill(addr >> 6, prefetch != 0);
}