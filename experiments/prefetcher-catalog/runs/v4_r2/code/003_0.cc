#include "pf_api.h"

namespace {
#define MIN_SUPPORT 4

const int SETS = 64;
const int WAYS = 12;
const int TABLE_SIZE = 512;
const int PENDING_SIZE = 64;
const int PENDING_WINDOW = 128;
const int INFLIGHT_SIZE = 64;
const int POLLUTION_SIZE = 128;

struct SetState {
  uint64_t line[WAYS];
  uint8_t rank[WAYS];
  bool valid[WAYS];
  bool prefetched[WAYS];
  uint64_t owner[WAYS];
};

struct PredictionEntry {
  uint64_t tag;
  uint64_t target;
  uint64_t alternate;
  uint8_t support;
  uint8_t alt_support;
  uint8_t good;
  uint8_t bad;
  bool valid;
};

struct PendingContext {
  uint64_t signature;
  uint32_t when;
  bool valid;
};

struct Inflight {
  uint64_t line;
  uint64_t owner;
  bool valid;
  bool late;
};

struct PollutionRecord {
  uint64_t victim;
  uint64_t candidate;
  uint64_t owner;
  uint32_t when;
  bool valid;
};

SetState l1[SETS];
PredictionEntry table[TABLE_SIZE];
PendingContext pending[PENDING_SIZE];
Inflight inflight[INFLIGHT_SIZE];
PollutionRecord pollution[POLLUTION_SIZE];
uint32_t operations;
int pending_cursor;
int pollution_cursor;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

int entry_index(uint64_t signature) {
  return static_cast<int>(mix64(signature) % TABLE_SIZE);
}

PredictionEntry *find_entry(uint64_t signature) {
  PredictionEntry &e = table[entry_index(signature)];
  return e.valid && e.tag == signature ? &e : nullptr;
}

PredictionEntry &get_entry(uint64_t signature) {
  PredictionEntry &e = table[entry_index(signature)];
  if (!e.valid || e.tag != signature) {
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.tag = signature;
  }
  return e;
}

void reward(uint64_t signature) {
  PredictionEntry *e = find_entry(signature);
  if (!e) return;
  if (e->good < 15) ++e->good;
  if (e->bad > 0) --e->bad;
}

void penalize(uint64_t signature) {
  PredictionEntry *e = find_entry(signature);
  if (!e) return;
  if (e->bad < 15) ++e->bad;
  if (e->good > 0) --e->good;
}

void train(uint64_t signature, uint64_t target) {
  PredictionEntry &e = get_entry(signature);
  if (e.support == 0) {
    e.target = target;
    e.support = 1;
    return;
  }
  if (e.target == target) {
    if (e.support < 15) ++e.support;
    if (e.alternate == target) {
      e.alternate = 0;
      e.alt_support = 0;
    }
    return;
  }
  if (e.alternate == target) {
    if (e.alt_support < 15) ++e.alt_support;
  } else if (e.alt_support == 0) {
    e.alternate = target;
    e.alt_support = 1;
  } else {
    --e.alt_support;
  }
  if (e.alt_support > e.support) {
    uint64_t old_target = e.target;
    uint8_t old_support = e.support;
    e.target = e.alternate;
    e.support = e.alt_support;
    e.alternate = old_target;
    e.alt_support = old_support;
  }
}

int find_way(int set, uint64_t line) {
  for (int w = 0; w < WAYS; ++w)
    if (l1[set].valid[w] && l1[set].line[w] == line) return w;
  return -1;
}

void touch_way(int set, int way) {
  if (way < 0 || way >= WAYS || !l1[set].valid[way]) return;
  uint8_t old_rank = l1[set].rank[way];
  for (int w = 0; w < WAYS; ++w) {
    if (w != way && l1[set].valid[w] && l1[set].rank[w] < old_rank)
      ++l1[set].rank[w];
  }
  l1[set].rank[way] = 0;
}

void install_way(int set, int way, uint64_t line, bool prefetched, uint64_t owner) {
  SetState &s = l1[set];
  if (s.valid[way]) {
    uint8_t old_rank = s.rank[way];
    for (int w = 0; w < WAYS; ++w)
      if (w != way && s.valid[w] && s.rank[w] > old_rank) --s.rank[w];
    s.valid[way] = false;
  }
  for (int w = 0; w < WAYS; ++w)
    if (s.valid[w] && s.rank[w] < WAYS - 1) ++s.rank[w];
  s.valid[way] = true;
  s.line[way] = line;
  s.rank[way] = 0;
  s.prefetched[way] = prefetched;
  s.owner[way] = owner;
}

uint64_t make_signature(int set, bool hit, int accessed_way) {
  const SetState &s = l1[set];
  uint64_t sig = static_cast<uint64_t>(set) & 63ULL;
  sig |= static_cast<uint64_t>(hit ? 1 : 0) << 6;
  unsigned accessed_age = 15;
  if (accessed_way >= 0 && accessed_way < WAYS && s.valid[accessed_way])
    accessed_age = s.rank[accessed_way];
  sig |= static_cast<uint64_t>(accessed_age & 15U) << 7;
  unsigned valid_count = 0;
  for (int w = 0; w < WAYS; ++w) {
    unsigned code = 15;
    if (s.valid[w]) {
      ++valid_count;
      unsigned coarse_age = static_cast<unsigned>(s.rank[w]) / 3U;
      if (coarse_age > 3) coarse_age = 3;
      code = 8U | coarse_age;
    }
    sig |= static_cast<uint64_t>(code & 15U) << (11 + 4 * w);
  }
  sig |= static_cast<uint64_t>(valid_count & 15U) << 59;
  return mix64(sig);
}

void add_pending(uint64_t signature) {
  for (int i = 0; i < PENDING_SIZE; ++i) {
    if (pending[i].valid && pending[i].signature == signature) {
      pending[i].when = operations;
      return;
    }
  }
  int slot = pending_cursor++ % PENDING_SIZE;
  pending[slot].signature = signature;
  pending[slot].when = operations;
  pending[slot].valid = true;
}

void train_pending(uint64_t target) {
  for (int i = 0; i < PENDING_SIZE; ++i) {
    if (!pending[i].valid) continue;
    uint32_t age = operations - pending[i].when;
    if (age <= static_cast<uint32_t>(PENDING_WINDOW))
      train(pending[i].signature, target);
    pending[i].valid = false;
  }
}

bool line_resident(uint64_t line) {
  int set = static_cast<int>(line & 63ULL);
  return find_way(set, line) >= 0;
}

int find_inflight(uint64_t line) {
  for (int i = 0; i < INFLIGHT_SIZE; ++i)
    if (inflight[i].valid && inflight[i].line == line) return i;
  return -1;
}

void add_pollution(uint64_t victim, uint64_t candidate, uint64_t owner) {
  if (victim == 0 || victim == candidate) return;
  int slot = pollution_cursor++ % POLLUTION_SIZE;
  pollution[slot].victim = victim;
  pollution[slot].candidate = candidate;
  pollution[slot].owner = owner;
  pollution[slot].when = operations;
  pollution[slot].valid = true;
}

void process_pollution_on_use(uint64_t candidate) {
  for (int i = 0; i < POLLUTION_SIZE; ++i)
    if (pollution[i].valid && pollution[i].candidate == candidate)
      pollution[i].valid = false;
}

void process_pollution_on_miss(uint64_t victim) {
  for (int i = 0; i < POLLUTION_SIZE; ++i) {
    if (!pollution[i].valid) continue;
    if (operations - pollution[i].when > 4096) {
      pollution[i].valid = false;
      continue;
    }
    if (pollution[i].victim == victim) {
      penalize(pollution[i].owner);
      pollution[i].valid = false;
    }
  }
}

void maybe_prefetch(uint64_t signature, uint64_t current_line) {
  PredictionEntry *e = find_entry(signature);
  if (!e || e->support < MIN_SUPPORT) return;
  if (e->bad > e->good + 2) return;
  uint64_t target = e->target;
  if (target == current_line || line_resident(target) || find_inflight(target) >= 0)
    return;
  if (prefetch_line(target << 6, 1) == 0) return;
  int slot = -1;
  for (int i = 0; i < INFLIGHT_SIZE; ++i)
    if (!inflight[i].valid) { slot = i; break; }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < INFLIGHT_SIZE; ++i)
      if (inflight[i].late && !inflight[slot].late) slot = i;
  }
  inflight[slot].line = target;
  inflight[slot].owner = signature;
  inflight[slot].valid = true;
  inflight[slot].late = false;
}
}

void pf_init() {
  memset(l1, 0, sizeof(l1));
  memset(table, 0, sizeof(table));
  memset(pending, 0, sizeof(pending));
  memset(inflight, 0, sizeof(inflight));
  memset(pollution, 0, sizeof(pollution));
  operations = 0;
  pending_cursor = 0;
  pollution_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++operations;
  uint64_t line = addr >> 6;
  int set = static_cast<int>(line & 63ULL);
  int way = find_way(set, line);
  bool hit = cache_hit != 0;
  uint64_t signature = make_signature(set, hit, way);

  if (useful_prefetch) {
    if (way >= 0 && l1[set].prefetched[way]) {
      reward(l1[set].owner[way]);
      l1[set].prefetched[way] = false;
    } else {
      int f = find_inflight(line);
      if (f >= 0) reward(inflight[f].owner);
    }
    process_pollution_on_use(line);
  }

  if (!hit) {
    int f = find_inflight(line);
    if (f >= 0 && !inflight[f].late) {
      penalize(inflight[f].owner);
      inflight[f].late = true;
    }
    process_pollution_on_miss(line);
  }

  maybe_prefetch(signature, line);
  if (!hit) train_pending(line);
  else if (way >= 0) touch_way(set, way);
  add_pending(signature);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;
  uint64_t line = addr >> 6;
  SetState &s = l1[set];

  if (s.valid[way] && s.prefetched[way] &&
      (evicted_addr == 0 || s.line[way] == (evicted_addr >> 6))) {
    penalize(s.owner[way]);
  }

  uint64_t owner = 0;
  bool is_prefetched = prefetch != 0;
  if (is_prefetched) {
    int f = find_inflight(line);
    if (f >= 0) {
      owner = inflight[f].owner;
      inflight[f].valid = false;
    }
    if (evicted_addr != 0) add_pollution(evicted_addr >> 6, line, owner);
  } else {
    int f = find_inflight(line);
    if (f >= 0) inflight[f].valid = false;
  }

  install_way(set, way, line, is_prefetched, owner);
}