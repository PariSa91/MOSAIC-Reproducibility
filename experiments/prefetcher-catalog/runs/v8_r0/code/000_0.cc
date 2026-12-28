#include "pf_api.h"

namespace {
static const uint32_t TABLE_SIZE = 768;
static const uint32_t SCAN_BATCH = 32;
static const uint32_t DEADLINE_MARGIN = 24;
static const uint32_t INITIAL_LATENCY = 12;

enum : uint8_t {
  VALID = 1u << 0,
  RESIDENT = 1u << 1,
  PENDING = 1u << 2,
  ISSUED = 1u << 3,
  PREFETCHED = 1u << 4
};

struct LineEntry {
  uint64_t tag;
  uint64_t last_demand_epoch;
  uint64_t issue_epoch;
  uint32_t interval;
  uint16_t latency;
  uint8_t confidence;
  uint8_t flags;
};

LineEntry entries[TABLE_SIZE];
uint64_t load_epoch;
uint32_t scan_cursor;

uint32_t index_for(uint64_t line) {
  line ^= line >> 29;
  line *= 0x9e3779b97f4a7c15ULL;
  line ^= line >> 32;
  return static_cast<uint32_t>(line % TABLE_SIZE);
}

LineEntry *find_line(uint64_t line) {
  LineEntry &e = entries[index_for(line)];
  if ((e.flags & VALID) == 0 || e.tag != line)
    return nullptr;
  return &e;
}

LineEntry &observe_line(uint64_t line) {
  LineEntry &e = entries[index_for(line)];
  if ((e.flags & VALID) == 0 || e.tag != line) {
    memset(&e, 0, sizeof(e));
    e.tag = line;
    e.flags = VALID;
    e.latency = INITIAL_LATENCY;
  }
  return e;
}

void mark_evicted(uint64_t line) {
  LineEntry *e = find_line(line);
  if (e != nullptr)
    e->flags &= static_cast<uint8_t>(~RESIDENT);
}

void examine_candidate(LineEntry &e) {
  if ((e.flags & VALID) == 0)
    return;

  if ((e.flags & PENDING) != 0 && load_epoch > e.issue_epoch) {
    const uint64_t timeout = static_cast<uint64_t>(e.latency) * 8 + DEADLINE_MARGIN * 4;
    if (load_epoch - e.issue_epoch > timeout)
      e.flags &= static_cast<uint8_t>(~PENDING);
  }

  if ((e.flags & RESIDENT) != 0 || (e.flags & PENDING) != 0 ||
      (e.flags & ISSUED) != 0 || e.interval == 0 || e.confidence < 3 ||
      e.last_demand_epoch == 0)
    return;

  const uint64_t target_epoch = e.last_demand_epoch + e.interval;
  if (load_epoch >= target_epoch)
    return;

  const uint64_t remaining = target_epoch - load_epoch;
  const uint64_t lead = static_cast<uint64_t>(e.latency) + DEADLINE_MARGIN;
  if (remaining > lead)
    return;

  if (prefetch_line(e.tag << 6, 1) != 0) {
    e.flags |= PENDING | ISSUED;
    e.issue_epoch = load_epoch;
  }
}
}

void pf_init() {
  memset(entries, 0, sizeof(entries));
  load_epoch = 0;
  scan_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_epoch;
  const uint64_t line = addr >> 6;
  LineEntry &e = observe_line(line);

  if (e.last_demand_epoch != 0) {
    uint64_t delta64 = load_epoch - e.last_demand_epoch;
    if (delta64 > 65535)
      delta64 = 65535;
    const uint32_t delta = static_cast<uint32_t>(delta64);

    if (e.interval == 0) {
      e.interval = delta;
      e.confidence = 1;
    } else {
      const uint32_t tolerance = std::max<uint32_t>(3, e.interval / 4);
      const uint32_t difference = delta > e.interval ? delta - e.interval : e.interval - delta;
      if (difference <= tolerance) {
        e.interval = static_cast<uint32_t>((static_cast<uint64_t>(e.interval) * 3 + delta) / 4);
        if (e.confidence < 7)
          ++e.confidence;
      } else if (difference > e.interval / 2) {
        if (e.confidence > 0)
          --e.confidence;
        if (e.confidence == 0) {
          e.interval = delta;
          e.confidence = 1;
        }
      } else {
        e.interval = static_cast<uint32_t>((static_cast<uint64_t>(e.interval) + delta) / 2);
      }
    }
  }

  if (useful_prefetch && e.confidence < 7)
    ++e.confidence;

  e.last_demand_epoch = load_epoch;
  e.flags &= static_cast<uint8_t>(~(PENDING | ISSUED | PREFETCHED));
  if (cache_hit)
    e.flags |= RESIDENT;
  else
    e.flags &= static_cast<uint8_t>(~RESIDENT);

  for (uint32_t i = 0; i < SCAN_BATCH; ++i) {
    examine_candidate(entries[scan_cursor]);
    ++scan_cursor;
    if (scan_cursor == TABLE_SIZE)
      scan_cursor = 0;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0)
    mark_evicted(evicted_addr >> 6);

  const uint64_t line = addr >> 6;
  LineEntry *e = find_line(line);
  if (e == nullptr)
    return;

  e->flags |= RESIDENT;
  if (prefetch) {
    if ((e->flags & PENDING) != 0 && load_epoch >= e->issue_epoch) {
      uint64_t age = load_epoch - e->issue_epoch;
      if (age < 1)
        age = 1;
      if (age > 512)
        age = 512;
      e->latency = static_cast<uint16_t>((static_cast<uint32_t>(e->latency) * 3 +
                                          static_cast<uint32_t>(age)) / 4);
      if (e->latency == 0)
        e->latency = 1;
    }
    e->flags &= static_cast<uint8_t>(~PENDING);
    e->flags |= PREFETCHED;
  } else {
    e->flags &= static_cast<uint8_t>(~(PENDING | PREFETCHED));
  }
}