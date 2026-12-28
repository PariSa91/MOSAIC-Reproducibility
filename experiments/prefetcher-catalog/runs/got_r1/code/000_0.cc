#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 1024;
constexpr int TRACK_ENTRIES = 8192;
constexpr int MIN_DEGREE = 1;
constexpr int MAX_DEGREE = 6;

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint16_t outcomes;
  uint16_t useful;
  uint8_t confidence;
  uint8_t degree;
  bool valid;
};

struct LineRecord {
  uint64_t line;
  uint64_t owner_ip;
  bool valid;
};

PcEntry pc_table[PC_ENTRIES];
LineRecord pending[TRACK_ENTRIES];
LineRecord prefetched[TRACK_ENTRIES];

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

inline size_t line_slot(uint64_t line) {
  return static_cast<size_t>(mix64(line) % TRACK_ENTRIES);
}

inline PcEntry* find_pc(uint64_t ip) {
  PcEntry& e = pc_table[ip % PC_ENTRIES];
  return (e.valid && e.tag == ip) ? &e : nullptr;
}

void record_outcome(uint64_t owner_ip, bool useful) {
  PcEntry* e = find_pc(owner_ip);
  if (e == nullptr)
    return;
  ++e->outcomes;
  if (useful)
    ++e->useful;
  if (e->outcomes >= 8) {
    if (e->useful * 4 >= e->outcomes * 3 && e->degree < MAX_DEGREE)
      ++e->degree;
    else if (e->useful * 5 <= e->outcomes * 2 && e->degree > MIN_DEGREE)
      --e->degree;
    e->outcomes = 0;
    e->useful = 0;
  }
}

bool is_pending(uint64_t line) {
  const LineRecord& r = pending[line_slot(line)];
  return r.valid && r.line == line;
}

void remember_pending(uint64_t line, uint64_t ip) {
  LineRecord& r = pending[line_slot(line)];
  r.line = line;
  r.owner_ip = ip;
  r.valid = true;
}

uint64_t pending_owner(uint64_t line) {
  LineRecord& r = pending[line_slot(line)];
  if (!r.valid || r.line != line)
    return 0;
  uint64_t owner = r.owner_ip;
  r.valid = false;
  return owner;
}

} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(pending, 0, sizeof(pending));
  memset(prefetched, 0, sizeof(prefetched));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) {
    LineRecord& r = prefetched[line_slot(line)];
    if (r.valid && r.line == line) {
      record_outcome(r.owner_ip, true);
      r.valid = false;
    }
  }

  PcEntry& e = pc_table[ip % PC_ENTRIES];
  if (!e.valid || e.tag != ip) {
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    e.degree = 3;
    return;
  }

  const int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (stride != 0) {
    if (stride == e.stride) {
      if (e.confidence < 3)
        ++e.confidence;
    } else {
      e.stride = stride;
      e.confidence = 1;
    }

    if (e.confidence >= 2) {
      for (int d = 1; d <= e.degree; ++d) {
        const int64_t target_signed = static_cast<int64_t>(line) + stride * d;
        if (target_signed < 0)
          break;
        const uint64_t target = static_cast<uint64_t>(target_signed);
        // Keep predictions within the current 4 KiB physical page.
        if ((target >> 6) != (line >> 6))
          break;
        if (is_pending(target))
          continue;
        if (prefetch_line(target << 6, 1) == 0)
          break;
        remember_pending(target, ip);
      }
    }
  } else {
    e.confidence = 0;
    e.stride = 0;
  }
  e.last_line = line;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    LineRecord& old = prefetched[line_slot(evicted_line)];
    if (old.valid && old.line == evicted_line) {
      record_outcome(old.owner_ip, false);
      old.valid = false;
    }
  }

  const uint64_t line = addr >> 6;
  LineRecord& existing = prefetched[line_slot(line)];
  if (existing.valid && existing.line == line)
    existing.valid = false;

  if (prefetch) {
    const uint64_t owner = pending_owner(line);
    LineRecord& r = prefetched[line_slot(line)];
    r.line = line;
    r.owner_ip = owner;
    r.valid = true;
  }
}