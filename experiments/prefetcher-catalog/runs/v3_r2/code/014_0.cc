#include "pf_api.h"

namespace {
constexpr uint32_t SETS = 64;
constexpr uint32_t WAYS = 12;
constexpr uint32_t ASSOC_ENTRIES = 512;
constexpr uint32_t EVENT_ENTRIES = 128;
constexpr uint32_t PENDING_ENTRIES = 128;
constexpr uint32_t LOAD_MISS_ENTRIES = 128;
constexpr uint32_t MAX_AGE = 512;

struct Association {
  uint64_t source_key;
  uint64_t target_line;
  uint8_t observations;
  uint8_t useful;
  uint8_t missed;
  uint8_t valid;
};

struct StoreEvent {
  uint64_t source_key;
  uint64_t source_line;
  uint64_t trained_line_a;
  uint64_t trained_line_b;
  uint32_t born;
  uint8_t confirmed;
  uint8_t trigger_pending;
  uint8_t valid;
  uint8_t pad;
};

struct Prediction {
  uint64_t line;
  uint32_t issued_at;
  uint16_t association_index;
  uint8_t valid;
  uint8_t pad;
};

struct LoadMiss {
  uint64_t line;
  uint8_t valid;
  uint8_t pad[7];
};

Association associations[ASSOC_ENTRIES];
StoreEvent events[EVENT_ENTRIES];
Prediction predictions[PENDING_ENTRIES];
LoadMiss load_misses[LOAD_MISS_ENTRIES];
uint64_t resident[SETS][WAYS];
uint8_t resident_valid[SETS][WAYS];
uint32_t demand_clock;
uint32_t event_cursor;
uint32_t prediction_cursor;
uint32_t load_miss_cursor;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

uint32_t line_set(uint64_t line) {
  return static_cast<uint32_t>(line) & (SETS - 1);
}

uint64_t store_context(uint64_t line) {
  // Combine the L1 set with the physical 4 KiB region containing the line.
  const uint64_t region = line >> 6;
  return mix64((region << 6) ^ line_set(line) ^ 0x9e3779b97f4a7c15ULL);
}

uint32_t association_slot(uint64_t source, uint64_t target) {
  return static_cast<uint32_t>(mix64(source ^ mix64(target))) & (ASSOC_ENTRIES - 1);
}

bool line_is_resident(uint64_t line) {
  const uint32_t set = line_set(line);
  for (uint32_t way = 0; way < WAYS; ++way)
    if (resident_valid[set][way] && resident[set][way] == line) return true;
  return false;
}

bool line_is_pending(uint64_t line) {
  for (const Prediction &p : predictions)
    if (p.valid && p.line == line) return true;
  return false;
}

void remember_load_miss(uint64_t line) {
  for (LoadMiss &m : load_misses) {
    if (m.valid && m.line == line) return;
  }
  LoadMiss &m = load_misses[load_miss_cursor++ & (LOAD_MISS_ENTRIES - 1)];
  m.line = line;
  m.valid = 1;
}

bool consume_load_miss(uint64_t line) {
  for (LoadMiss &m : load_misses) {
    if (m.valid && m.line == line) {
      m.valid = 0;
      return true;
    }
  }
  return false;
}

void add_store_event(uint64_t line) {
  StoreEvent &e = events[event_cursor++ & (EVENT_ENTRIES - 1)];
  e.source_key = store_context(line);
  e.source_line = line;
  e.trained_line_a = UINT64_MAX;
  e.trained_line_b = UINT64_MAX;
  e.born = demand_clock;
  e.confirmed = 0;
  e.trigger_pending = 1;
  e.valid = 1;
}

void train_association(uint64_t source, uint64_t target) {
  const uint32_t slot = association_slot(source, target);
  Association &a = associations[slot];
  if (!a.valid || a.source_key != source || a.target_line != target) {
    a.source_key = source;
    a.target_line = target;
    a.observations = 1;
    a.useful = 0;
    a.missed = 0;
    a.valid = 1;
    return;
  }
  if (a.observations < 15) ++a.observations;
}

void record_prediction_result(uint64_t line) {
  for (Prediction &p : predictions) {
    if (!p.valid || p.line != line) continue;
    if (p.association_index < ASSOC_ENTRIES) {
      Association &a = associations[p.association_index];
      if (a.valid && a.target_line == line) {
        if (a.useful < 15) ++a.useful;
        if (a.missed > 0) --a.missed;
      }
    }
    p.valid = 0;
  }
}

bool issue_target(uint64_t target, uint32_t assoc_index) {
  if (line_is_resident(target) || line_is_pending(target)) return false;

  Association &a = associations[assoc_index];
  const bool promote = a.useful != 0 && a.useful > a.missed;
  if (prefetch_line(target << 6, promote ? 1 : 0) == 0) return false;

  Prediction &p = predictions[prediction_cursor++ & (PENDING_ENTRIES - 1)];
  p.line = target;
  p.issued_at = demand_clock;
  p.association_index = static_cast<uint16_t>(assoc_index);
  p.valid = 1;
  return true;
}

void process_store_triggers() {
  // Each observed store-origin fill can launch only a small number of targets.
  for (StoreEvent &e : events) {
    if (!e.valid || !e.trigger_pending) continue;
    e.trigger_pending = 0;

    int issued = 0;
    for (uint32_t i = 0; i < ASSOC_ENTRIES && issued < 2; ++i) {
      Association &a = associations[i];
      if (!a.valid || a.source_key != e.source_key ||
          a.observations < 2 || a.missed >= 3)
        continue;
      if (a.target_line == e.source_line || line_is_resident(a.target_line) ||
          line_is_pending(a.target_line))
        continue;

      // Prefer associations supported by repeated transitions and prior demand
      // use; a simple bounded scan is sufficient for this compact table.
      bool better_exists = false;
      const int score = 4 * static_cast<int>(a.observations) +
                        2 * static_cast<int>(a.useful) -
                        3 * static_cast<int>(a.missed);
      for (uint32_t j = 0; j < i; ++j) {
        const Association &b = associations[j];
        if (b.valid && b.source_key == e.source_key && b.observations >= 2 &&
            b.missed < 3 && b.target_line != e.source_line &&
            !line_is_resident(b.target_line) && !line_is_pending(b.target_line)) {
          const int other = 4 * static_cast<int>(b.observations) +
                            2 * static_cast<int>(b.useful) -
                            3 * static_cast<int>(b.missed);
          if (other > score) better_exists = true;
        }
      }
      if (better_exists) continue;
      if (issue_target(a.target_line, i)) ++issued;
    }
  }
}

void age_predictions() {
  for (Prediction &p : predictions) {
    if (!p.valid || demand_clock - p.issued_at <= MAX_AGE) continue;
    if (p.association_index < ASSOC_ENTRIES) {
      Association &a = associations[p.association_index];
      if (a.valid && a.target_line == p.line) {
        if (a.missed < 15) ++a.missed;
        if (a.missed >= 3 && a.observations > 1) --a.observations;
      }
    }
    p.valid = 0;
  }
}

void train_from_load(uint64_t line) {
  // A store-origin event is confirmed only by a later load of that very line.
  // Subsequent load addresses become its learned read-demand successors.
  for (StoreEvent &e : events) {
    if (!e.valid || demand_clock - e.born > MAX_AGE) {
      e.valid = 0;
      continue;
    }
    if (!e.confirmed && e.source_line == line) {
      e.confirmed = 1;
      continue;
    }
    if (!e.confirmed || e.source_line == line ||
        e.trained_line_a == line || e.trained_line_b == line)
      continue;

    train_association(e.source_key, line);
    if (e.trained_line_a == UINT64_MAX)
      e.trained_line_a = line;
    else
      e.trained_line_b = line;
  }
}
} // namespace

void pf_init() {
  memset(associations, 0, sizeof(associations));
  memset(events, 0, sizeof(events));
  memset(predictions, 0, sizeof(predictions));
  memset(load_misses, 0, sizeof(load_misses));
  memset(resident, 0, sizeof(resident));
  memset(resident_valid, 0, sizeof(resident_valid));
  demand_clock = 0;
  event_cursor = 0;
  prediction_cursor = 0;
  load_miss_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)useful_prefetch;
  (void)type;
  ++demand_clock;
  const uint64_t line = addr >> 6;

  age_predictions();
  record_prediction_result(line);
  process_store_triggers();
  train_from_load(line);

  if (!cache_hit) remember_load_miss(line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  if (set < 0 || set >= static_cast<int>(SETS) ||
      way < 0 || way >= static_cast<int>(WAYS))
    return;

  const uint64_t line = addr >> 6;
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    for (uint32_t w = 0; w < WAYS; ++w) {
      if (resident_valid[set][w] && resident[set][w] == evicted_line)
        resident_valid[set][w] = 0;
    }
  }
  resident[set][way] = line;
  resident_valid[set][way] = 1;

  if (prefetch) return;

  // A non-prefetch fill matching a pending load miss is a load fill. Other
  // demand fills are treated as store allocations and become training events.
  if (!consume_load_miss(line)) add_store_event(line);
}