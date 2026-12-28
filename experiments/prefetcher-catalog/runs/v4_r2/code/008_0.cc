#include "pf_api.h"

namespace {
constexpr int CANDIDATES = 512;
constexpr int PENDING = 128;
constexpr int LEDGER = 256;
constexpr int PRESSURE_BINS = 4;
constexpr int COST_MULTIPLIER = 2; // Higher values require stronger evidence for L1 admission.
constexpr uint64_t STALE_AFTER = 32768;
constexpr uint64_t RETRY_AFTER = 64;
constexpr uint64_t HIT_COOLDOWN = 96;

struct Candidate {
  uint64_t line;
  uint64_t last_seen;
  uint64_t last_issue;
  uint64_t last_hit;
  uint8_t misses;
  bool valid;
};
struct ClassStats {
  uint16_t benefit;
  uint16_t cost;
};
struct PendingRequest {
  uint64_t line;
  uint64_t age;
  uint8_t cls;
  bool valid;
};
struct FillRecord {
  uint64_t line;
  uint64_t victim;
  uint64_t age;
  uint8_t cls;
  bool victim_valid;
  bool used;
  bool valid;
};

Candidate candidates[CANDIDATES];
ClassStats stats[64][PRESSURE_BINS];
PendingRequest pending[PENDING];
FillRecord ledger[LEDGER];
uint16_t pressure[64];
uint64_t now;
uint64_t fill_cursor;
uint64_t ledger_cursor;

uint8_t pressure_bin(int set) {
  const uint16_t p = pressure[set & 63];
  return p == 0 ? 0 : (p == 1 ? 1 : (p == 2 ? 2 : 3));
}
uint8_t class_id(uint64_t line) {
  const int set = static_cast<int>(line & 63);
  return static_cast<uint8_t>(set * PRESSURE_BINS + pressure_bin(set));
}
ClassStats &class_stats(uint8_t cls) {
  return stats[(cls / PRESSURE_BINS) & 63][cls % PRESSURE_BINS];
}
void add_benefit(uint8_t cls, unsigned amount) {
  ClassStats &s = class_stats(cls);
  const unsigned n = static_cast<unsigned>(s.benefit) + amount;
  s.benefit = static_cast<uint16_t>(n > 30000 ? 30000 : n);
}
void add_cost(uint8_t cls, unsigned amount) {
  ClassStats &s = class_stats(cls);
  const unsigned n = static_cast<unsigned>(s.cost) + amount;
  s.cost = static_cast<uint16_t>(n > 30000 ? 30000 : n);
}
void tick() {
  ++now;
  if ((now & 255) == 0) {
    for (int i = 0; i < 64; ++i)
      if (pressure[i] != 0) --pressure[i];
  }
  if ((now & 16383) == 0) {
    for (int s = 0; s < 64; ++s)
      for (int b = 0; b < PRESSURE_BINS; ++b) {
        stats[s][b].benefit >>= 1;
        stats[s][b].cost >>= 1;
      }
  }
}
int find_candidate(uint64_t line) {
  for (int i = 0; i < CANDIDATES; ++i)
    if (candidates[i].valid && candidates[i].line == line) return i;
  return -1;
}
void observe_miss(uint64_t line) {
  int i = find_candidate(line);
  if (i < 0) {
    i = 0;
    for (int j = 0; j < CANDIDATES; ++j) {
      if (!candidates[j].valid) { i = j; break; }
      if (candidates[j].last_seen < candidates[i].last_seen) i = j;
    }
    candidates[i] = Candidate{line, now, 0, 0, 1, true};
    return;
  }
  Candidate &c = candidates[i];
  c.last_seen = now;
  if (c.misses < 15) ++c.misses;
}
bool tracked_line(uint64_t line) {
  for (int i = 0; i < PENDING; ++i)
    if (pending[i].valid && pending[i].line == line) return true;
  for (int i = 0; i < LEDGER; ++i)
    if (ledger[i].valid && ledger[i].line == line) return true;
  return false;
}
void save_pending(uint64_t line, uint8_t cls) {
  int slot = -1;
  for (int i = 0; i < PENDING; ++i)
    if (!pending[i].valid) { slot = i; break; }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < PENDING; ++i)
      if (pending[i].age < pending[slot].age) slot = i;
  }
  pending[slot] = PendingRequest{line, now, cls, true};
}
void note_eviction(uint64_t line) {
  if (line == 0) return;
  for (int i = 0; i < LEDGER; ++i) {
    FillRecord &r = ledger[i];
    if (r.valid && r.line == line) {
      if (!r.used) add_cost(r.cls, 1);
      r.valid = false;
    }
  }
}
void note_victim_demand(uint64_t line) {
  for (int i = 0; i < LEDGER; ++i) {
    FillRecord &r = ledger[i];
    if (r.valid && !r.used && r.victim_valid && r.victim == line) {
      add_cost(r.cls, 3);
      r.victim_valid = false;
    }
  }
}
void note_prefetch_use(uint64_t line) {
  for (int i = 0; i < LEDGER; ++i) {
    FillRecord &r = ledger[i];
    if (r.valid && r.line == line && !r.used) {
      r.used = true;
      add_benefit(r.cls, 4);
      return;
    }
  }
}
int choose_candidate(uint64_t current_line) {
  int best = -1;
  int best_score = -1000000;
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &c = candidates[i];
    if (!c.valid || c.line == current_line || c.misses < 2) continue;
    const uint64_t age = now - c.last_seen;
    if (age > STALE_AFTER) continue;
    if (c.last_issue != 0 && now - c.last_issue < RETRY_AFTER) continue;
    if (c.last_hit != 0 && now - c.last_hit < HIT_COOLDOWN) continue;
    if (tracked_line(c.line)) continue;
    int score = static_cast<int>(c.misses) * 32 - static_cast<int>(age / 256);
    if (score > best_score) { best_score = score; best = i; }
  }
  return best;
}
void issue_candidate(int idx) {
  Candidate &c = candidates[idx];
  const uint8_t cls = class_id(c.line);
  ClassStats &s = class_stats(cls);
  const bool bootstrap = c.misses >= 3 && s.benefit + s.cost < 4;
  const bool admit_l1 = bootstrap ||
      (static_cast<unsigned>(s.benefit) >=
       static_cast<unsigned>(COST_MULTIPLIER) * s.cost + 1);
  const bool route_l2 = !admit_l1 && c.misses >= 3 &&
      static_cast<int>(s.benefit) + 4 >=
      static_cast<int>(COST_MULTIPLIER) * s.cost;
  if (!admit_l1 && !route_l2) return;

  c.last_issue = now;
  const int accepted = prefetch_line(c.line << 6, admit_l1 ? 1 : 0);
  if (accepted != 0) {
    add_cost(cls, 1); // Account for competition for memory service.
    if (admit_l1) save_pending(c.line, cls);
  }
}
}

void pf_init() {
  memset(candidates, 0, sizeof(candidates));
  memset(stats, 0, sizeof(stats));
  memset(pending, 0, sizeof(pending));
  memset(ledger, 0, sizeof(ledger));
  memset(pressure, 0, sizeof(pressure));
  now = 0;
  fill_cursor = 0;
  ledger_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  tick();
  const uint64_t line = addr >> 6;

  if (useful_prefetch) note_prefetch_use(line);
  note_victim_demand(line);

  const int chosen = choose_candidate(line);
  if (chosen >= 0) issue_candidate(chosen);

  if (cache_hit) {
    const int ci = find_candidate(line);
    if (ci >= 0) candidates[ci].last_hit = now;
  } else {
    observe_miss(line);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set >= 0 && set < 64 && pressure[set] < 255) ++pressure[set];
  if (evicted_addr != 0) note_eviction(evicted_addr >> 6);
  if (!prefetch) return;

  const uint64_t line = addr >> 6;
  uint8_t cls = class_id(line);
  for (int i = 0; i < PENDING; ++i) {
    if (pending[i].valid && pending[i].line == line) {
      cls = pending[i].cls;
      pending[i].valid = false;
      break;
    }
  }
  const int slot = static_cast<int>(ledger_cursor++ % LEDGER);
  if (ledger[slot].valid && !ledger[slot].used)
    add_cost(ledger[slot].cls, 1);
  ledger[slot] = FillRecord{line, evicted_addr >> 6, now, cls,
                            evicted_addr != 0, false, true};
}