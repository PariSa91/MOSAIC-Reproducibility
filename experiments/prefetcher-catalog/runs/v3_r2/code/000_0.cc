#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int WAYS = 12;
constexpr int RECORDS_PER_SET = 16;
constexpr int EVICT_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr int OUTSTANDING_SLOTS = 1024;

// A zero tag_plus_one denotes an empty eviction record.
struct EvictionRecord {
  uint64_t tag_plus_one;
  uint32_t last_set_fill;
  uint16_t interval;
  uint8_t confidence;
  uint8_t state; // bit 0: request issued; bits 1..3: overdue-aging steps
};
static_assert(sizeof(EvictionRecord) == 16, "eviction record layout");

EvictionRecord eviction_records[EVICT_RECORDS];
uint32_t set_fill_count[NUM_SETS];
// Store line+1, so physical line zero can be represented as resident.
uint64_t resident[NUM_SETS][WAYS];
// Open-addressed request set: 0 is empty, UINT64_MAX is a tombstone.
uint64_t outstanding[OUTSTANDING_SLOTS];
uint32_t scan_cursor;

uint64_t line_hash(uint64_t line) {
  line ^= line >> 23;
  line *= 0x2127599bf4325c37ULL;
  line ^= line >> 47;
  return line;
}

int record_index(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line & (NUM_SETS - 1));
  const uint32_t slot = static_cast<uint32_t>(line_hash(line >> 6)) & (RECORDS_PER_SET - 1);
  return static_cast<int>(set * RECORDS_PER_SET + slot);
}

bool is_resident(uint64_t line) {
  const uint64_t wanted = line + 1;
  const uint32_t set = static_cast<uint32_t>(line & (NUM_SETS - 1));
  for (int way = 0; way < WAYS; ++way)
    if (resident[set][way] == wanted) return true;
  return false;
}

bool is_outstanding(uint64_t line) {
  const uint64_t wanted = line + 1;
  uint32_t slot = static_cast<uint32_t>(line_hash(line)) & (OUTSTANDING_SLOTS - 1);
  for (int probe = 0; probe < OUTSTANDING_SLOTS; ++probe) {
    const uint64_t value = outstanding[slot];
    if (value == 0) return false;
    if (value == wanted) return true;
    slot = (slot + 1) & (OUTSTANDING_SLOTS - 1);
  }
  return false;
}

void add_outstanding(uint64_t line) {
  const uint64_t wanted = line + 1;
  uint32_t slot = static_cast<uint32_t>(line_hash(line)) & (OUTSTANDING_SLOTS - 1);
  uint32_t first_tombstone = OUTSTANDING_SLOTS;
  for (int probe = 0; probe < OUTSTANDING_SLOTS; ++probe) {
    const uint64_t value = outstanding[slot];
    if (value == wanted) return;
    if (value == UINT64_MAX && first_tombstone == OUTSTANDING_SLOTS)
      first_tombstone = slot;
    if (value == 0) {
      outstanding[first_tombstone == OUTSTANDING_SLOTS ? slot : first_tombstone] = wanted;
      return;
    }
    slot = (slot + 1) & (OUTSTANDING_SLOTS - 1);
  }
  if (first_tombstone != OUTSTANDING_SLOTS) outstanding[first_tombstone] = wanted;
}

void remove_outstanding(uint64_t line) {
  const uint64_t wanted = line + 1;
  uint32_t slot = static_cast<uint32_t>(line_hash(line)) & (OUTSTANDING_SLOTS - 1);
  for (int probe = 0; probe < OUTSTANDING_SLOTS; ++probe) {
    const uint64_t value = outstanding[slot];
    if (value == 0) return;
    if (value == wanted) {
      outstanding[slot] = UINT64_MAX;
      return;
    }
    slot = (slot + 1) & (OUTSTANDING_SLOTS - 1);
  }
}

void clear_eviction_record(uint64_t line) {
  EvictionRecord &r = eviction_records[record_index(line)];
  if (r.tag_plus_one == line + 1) r.tag_plus_one = 0;
}

void train_return(uint64_t line) {
  EvictionRecord &r = eviction_records[record_index(line)];
  if (r.tag_plus_one != line + 1) return;

  const uint32_t set = static_cast<uint32_t>(line & (NUM_SETS - 1));
  uint32_t observed = set_fill_count[set] - r.last_set_fill;
  if (observed == 0) observed = 1;
  if (observed > 65535) observed = 65535;

  if (r.interval == 0) {
    r.interval = static_cast<uint16_t>(observed);
    r.confidence = 1;
  } else {
    const uint32_t old_interval = r.interval;
    const uint32_t difference = observed > old_interval ? observed - old_interval : old_interval - observed;
    const uint32_t tolerance = std::max<uint32_t>(2, old_interval / 4);
    if (difference <= tolerance) {
      if (r.confidence < 3) ++r.confidence;
    } else if (r.confidence > 0) {
      --r.confidence;
    }
    uint32_t updated = (3 * old_interval + observed + 2) / 4;
    if (updated == 0) updated = 1;
    if (updated > 65535) updated = 65535;
    r.interval = static_cast<uint16_t>(updated);
  }
  r.last_set_fill = set_fill_count[set];
  r.state = 0;
}

void consider_record(int index, uint64_t current_line) {
  EvictionRecord &r = eviction_records[index];
  if (r.tag_plus_one == 0 || r.interval == 0) return;

  const uint64_t line = r.tag_plus_one - 1;
  const uint32_t set = static_cast<uint32_t>(line & (NUM_SETS - 1));
  const uint32_t elapsed = set_fill_count[set] - r.last_set_fill;
  const uint32_t interval = r.interval;
  const uint32_t tolerance = std::max<uint32_t>(2, interval / 4);

  // Age a prediction after it has passed without a return. Large, stale
  // intervals are discarded rather than occupying the bounded directory.
  if (elapsed > interval + tolerance) {
    const uint32_t window = std::max<uint32_t>(1, interval + tolerance);
    uint32_t steps = 1 + (elapsed - interval - tolerance - 1) / window;
    uint32_t old_steps = (r.state >> 1) & 7;
    if (steps > 7) steps = 7;
    if (steps > old_steps) {
      const uint32_t decrement = steps - old_steps;
      r.confidence = decrement >= r.confidence ? 0 : static_cast<uint8_t>(r.confidence - decrement);
      r.state = static_cast<uint8_t>((r.state & 1) | (steps << 1));
    }
    if (elapsed > interval * 8 + 64) {
      r.tag_plus_one = 0;
      return;
    }
  }

  if (r.confidence < 2 || (r.state & 1) || elapsed >= interval) return;
  const uint32_t lead = r.confidence >= 3 ? 2 : 1;
  if (elapsed + lead < interval) return;
  if (line == current_line || is_resident(line) || is_outstanding(line)) return;

  if (prefetch_line(line << 6, 1) != 0) {
    add_outstanding(line);
    r.state |= 1;
  }
}

void scan_set(uint32_t set, uint64_t current_line) {
  const int base = static_cast<int>(set * RECORDS_PER_SET);
  for (int slot = 0; slot < RECORDS_PER_SET; ++slot)
    consider_record(base + slot, current_line);
}
} // namespace

void pf_init() {
  memset(eviction_records, 0, sizeof(eviction_records));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(resident, 0, sizeof(resident));
  memset(outstanding, 0, sizeof(outstanding));
  scan_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)useful_prefetch;
  (void)type;
  const uint64_t line = addr >> 6;

  if (!cache_hit) train_return(line);

  // The accessed set is checked immediately; rotating background scans let
  // other sets schedule their returns before their next demand access.
  const uint32_t current_set = static_cast<uint32_t>(line & (NUM_SETS - 1));
  scan_set(current_set, line);
  for (int i = 0; i < 4; ++i) {
    const uint32_t set = scan_cursor++ & (NUM_SETS - 1);
    if (set != current_set) scan_set(set, line);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)prefetch;
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= WAYS) return;

  ++set_fill_count[set];
  clear_eviction_record(line);
  remove_outstanding(line);
  resident[set][way] = line + 1;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    resident[set][way] = line + 1;
    EvictionRecord &r = eviction_records[record_index(evicted_line)];
    if (r.tag_plus_one != evicted_line + 1) {
      r.interval = 0;
      r.confidence = 0;
    }
    r.tag_plus_one = evicted_line + 1;
    r.last_set_fill = set_fill_count[set];
    r.state = 0;
  }
}