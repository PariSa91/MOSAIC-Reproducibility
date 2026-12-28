#include "pf_api.h"

namespace {
#define REUSE_WINDOW 64

constexpr uint32_t MAX_INTERVAL = 1u << 20;
constexpr unsigned TABLE_SIZE = 512;
constexpr unsigned TABLE_MASK = TABLE_SIZE - 1;
constexpr unsigned PROBES = 16;
constexpr uint8_t CONFIDENCE_TO_PREFETCH = 2;

enum : uint8_t {
  VALID = 1,
  HAS_DEMAND = 2,
  RESIDENT = 4,
  IN_FLIGHT = 8,
  PREFETCH_PENDING = 16
};

struct Entry {
  uint64_t tag;
  uint64_t last_demand;
  uint64_t issued_target;
  uint32_t interval;
  uint8_t confidence;
  uint8_t flags;
};

Entry entries[TABLE_SIZE];
uint64_t load_clock;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

unsigned index_for(uint64_t line) {
  return static_cast<unsigned>(mix64(line) & TABLE_MASK);
}

Entry* find_entry(uint64_t line) {
  Entry& e = entries[index_for(line)];
  if ((e.flags & VALID) && e.tag == line)
    return &e;
  return nullptr;
}

Entry* get_entry(uint64_t line) {
  unsigned index = index_for(line);
  Entry& e = entries[index];
  if (!(e.flags & VALID) || e.tag != line) {
    e = Entry{};
    e.tag = line;
    e.flags = VALID;
  }
  return &e;
}

uint32_t bounded_delta(uint64_t delta) {
  if (delta == 0)
    return 1;
  if (delta > MAX_INTERVAL)
    return MAX_INTERVAL;
  return static_cast<uint32_t>(delta);
}

void record_demand(Entry& e, bool cache_hit, bool useful_prefetch) {
  if (e.flags & HAS_DEMAND) {
    uint32_t delta = bounded_delta(load_clock - e.last_demand);
    if (e.interval == 0) {
      e.interval = delta;
      if (e.confidence < 1)
        e.confidence = 1;
    } else {
      bool consistent = (static_cast<uint64_t>(delta) * 2 >= e.interval) &&
                        (static_cast<uint64_t>(delta) <= static_cast<uint64_t>(e.interval) * 2);
      if (consistent) {
        uint64_t smoothed = static_cast<uint64_t>(e.interval) * 3 + delta;
        e.interval = static_cast<uint32_t>(smoothed / 4);
        if (e.confidence < 7)
          ++e.confidence;
      } else {
        uint64_t smoothed = static_cast<uint64_t>(e.interval) * 3 + delta;
        e.interval = static_cast<uint32_t>(smoothed / 4);
        if (e.confidence > 0)
          --e.confidence;
      }
    }
  }

  e.last_demand = load_clock;
  e.flags |= HAS_DEMAND;
  if (cache_hit) {
    e.flags |= RESIDENT;
    e.flags &= static_cast<uint8_t>(~IN_FLIGHT);
  } else {
    e.flags &= static_cast<uint8_t>(~RESIDENT);
  }

  if (useful_prefetch) {
    e.flags &= static_cast<uint8_t>(~PREFETCH_PENDING);
    if (e.confidence < 7)
      ++e.confidence;
  }
}

void record_eviction(uint64_t line) {
  Entry* e = find_entry(line);
  if (!e)
    return;
  e->flags &= static_cast<uint8_t>(~RESIDENT);
  e->flags &= static_cast<uint8_t>(~IN_FLIGHT);
  if (e->flags & PREFETCH_PENDING) {
    e->flags &= static_cast<uint8_t>(~PREFETCH_PENDING);
    if (e->confidence > 0)
      --e->confidence;
  }
}
} // namespace

void pf_init() {
  memset(entries, 0, sizeof(entries));
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;
  Entry& current = *get_entry(line);
  record_demand(current, cache_hit != 0, useful_prefetch != 0);

  // Sample a different, deterministic spread of the bounded table on every load.
  uint64_t seed = mix64(line ^ mix64(ip) ^ mix64(load_clock * 0x9e3779b97f4a7c15ULL));
  unsigned index = static_cast<unsigned>(seed & TABLE_MASK);
  unsigned step = static_cast<unsigned>((seed >> 32) & TABLE_MASK) | 1u;
  step &= TABLE_MASK;
  if (step == 0)
    step = 1;

  Entry* best = nullptr;
  uint64_t best_delta = 0;
  for (unsigned n = 0; n < PROBES; ++n) {
    Entry& e = entries[index];
    if ((e.flags & (VALID | HAS_DEMAND)) == (VALID | HAS_DEMAND) &&
        !(e.flags & (RESIDENT | IN_FLIGHT)) &&
        e.confidence >= CONFIDENCE_TO_PREFETCH && e.interval != 0) {
      uint64_t target = e.last_demand + e.interval;
      if (target > load_clock) {
        uint64_t delta = target - load_clock;
        if (delta <= REUSE_WINDOW &&
            (e.issued_target != target) &&
            (!best || e.confidence > best->confidence ||
             (e.confidence == best->confidence && delta < best_delta))) {
          best = &e;
          best_delta = delta;
        }
      }
    }
    index = (index + step) & TABLE_MASK;
  }

  if (best) {
    uint64_t target_line = best->tag;
    if (prefetch_line(target_line << 6, 1) != 0) {
      best->issued_target = best->last_demand + best->interval;
      best->flags |= IN_FLIGHT;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0)
    record_eviction(evicted_addr >> 6);

  uint64_t line = addr >> 6;
  Entry* e = prefetch ? get_entry(line) : find_entry(line);
  if (!e)
    e = get_entry(line);
  e->flags |= RESIDENT;
  e->flags &= static_cast<uint8_t>(~IN_FLIGHT);
  if (prefetch)
    e->flags |= PREFETCH_PENDING;
  else
    e->flags &= static_cast<uint8_t>(~PREFETCH_PENDING);
}