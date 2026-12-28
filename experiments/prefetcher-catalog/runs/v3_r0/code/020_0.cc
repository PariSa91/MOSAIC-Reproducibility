#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int VICTIMS_PER_SET = 24;
constexpr int MISS_BUCKETS = 256;
constexpr int MISS_WAYS = 4;
constexpr int PENDING_BUCKETS = 256;
constexpr int PENDING_WAYS = 4;
constexpr uint64_t RECORD_LIFETIME = 65536;
constexpr uint64_t CONFIDENCE_DECAY_PERIOD = 4096;
constexpr uint64_t TRACK_LIFETIME = 65536;

struct CacheWay {
  uint64_t line;
  uint64_t last_use;
  bool valid;
};

struct VictimRecord {
  uint64_t line;
  uint64_t evictor_ip;
  uint64_t last_event;
  uint64_t last_return;
  uint8_t returns;
  bool valid;
};

struct MissRecord {
  uint64_t line;
  uint64_t ip;
  uint64_t last_event;
  bool valid;
};

struct PendingRecord {
  uint64_t line;
  uint64_t last_event;
  bool valid;
};

CacheWay ways[NUM_SETS][NUM_WAYS];
VictimRecord victims[NUM_SETS][VICTIMS_PER_SET];
MissRecord recent_misses[MISS_BUCKETS][MISS_WAYS];
PendingRecord pending[PENDING_BUCKETS][PENDING_WAYS];
uint64_t event_count;

int set_for_line(uint64_t line) {
  return static_cast<int>(line % NUM_SETS);
}

int find_way(int set, uint64_t line) {
  for (int w = 0; w < NUM_WAYS; ++w)
    if (ways[set][w].valid && ways[set][w].line == line) return w;
  return -1;
}

void remember_miss(uint64_t line, uint64_t ip) {
  const int bucket = static_cast<int>(line % MISS_BUCKETS);
  int slot = -1;
  for (int i = 0; i < MISS_WAYS; ++i) {
    MissRecord &r = recent_misses[bucket][i];
    if (r.valid && event_count - r.last_event > TRACK_LIFETIME) r.valid = false;
    if (r.valid && r.line == line) {
      slot = i;
      break;
    }
    if (!r.valid && slot < 0) slot = i;
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < MISS_WAYS; ++i)
      if (recent_misses[bucket][i].last_event < recent_misses[bucket][slot].last_event)
        slot = i;
  }
  recent_misses[bucket][slot] = MissRecord{line, ip, event_count, true};
}

bool take_miss_ip(uint64_t line, uint64_t &ip) {
  const int bucket = static_cast<int>(line % MISS_BUCKETS);
  for (int i = 0; i < MISS_WAYS; ++i) {
    MissRecord &r = recent_misses[bucket][i];
    if (r.valid && event_count - r.last_event > TRACK_LIFETIME) r.valid = false;
    if (r.valid && r.line == line) {
      ip = r.ip;
      r.valid = false;
      return true;
    }
  }
  return false;
}

int find_victim_record(int set, uint64_t line, uint64_t ip) {
  for (int i = 0; i < VICTIMS_PER_SET; ++i) {
    const VictimRecord &r = victims[set][i];
    if (r.valid && r.line == line && r.evictor_ip == ip) return i;
  }
  return -1;
}

int allocate_victim_record(int set) {
  for (int i = 0; i < VICTIMS_PER_SET; ++i)
    if (!victims[set][i].valid) return i;
  int oldest = 0;
  for (int i = 1; i < VICTIMS_PER_SET; ++i)
    if (victims[set][i].last_event < victims[set][oldest].last_event) oldest = i;
  return oldest;
}

void record_eviction(int set, uint64_t victim_line, uint64_t evictor_ip) {
  int index = find_victim_record(set, victim_line, evictor_ip);
  if (index < 0) {
    index = allocate_victim_record(set);
    victims[set][index] = VictimRecord{victim_line, evictor_ip, event_count,
                                       0, 0, true};
  } else {
    victims[set][index].last_event = event_count;
  }
}

void observe_return(uint64_t line) {
  const int set = set_for_line(line);
  for (int i = 0; i < VICTIMS_PER_SET; ++i) {
    VictimRecord &r = victims[set][i];
    if (!r.valid || r.line != line || event_count - r.last_event > RECORD_LIFETIME)
      continue;
    if (r.returns < 7) ++r.returns;
    r.last_return = event_count;
    r.last_event = event_count;
  }
}

int effective_confidence(const VictimRecord &r) {
  if (r.returns == 0 || r.last_return == 0) return 0;
  const uint64_t age = event_count - r.last_return;
  if (age > RECORD_LIFETIME) return 0;
  const uint64_t decay = age / CONFIDENCE_DECAY_PERIOD;
  if (decay >= r.returns) return 0;
  return static_cast<int>(r.returns - decay);
}

int pending_bucket(uint64_t line) {
  return static_cast<int>(line % PENDING_BUCKETS);
}

bool is_pending(uint64_t line) {
  const int bucket = pending_bucket(line);
  for (int i = 0; i < PENDING_WAYS; ++i) {
    PendingRecord &r = pending[bucket][i];
    if (r.valid && event_count - r.last_event > TRACK_LIFETIME) r.valid = false;
    if (r.valid && r.line == line) return true;
  }
  return false;
}

void remember_pending(uint64_t line) {
  const int bucket = pending_bucket(line);
  int slot = -1;
  for (int i = 0; i < PENDING_WAYS; ++i) {
    PendingRecord &r = pending[bucket][i];
    if (r.valid && event_count - r.last_event > TRACK_LIFETIME) r.valid = false;
    if (!r.valid) {
      slot = i;
      break;
    }
    if (slot < 0 || r.last_event < pending[bucket][slot].last_event) slot = i;
  }
  pending[bucket][slot] = PendingRecord{line, event_count, true};
}

void clear_pending(uint64_t line) {
  const int bucket = pending_bucket(line);
  for (int i = 0; i < PENDING_WAYS; ++i)
    if (pending[bucket][i].valid && pending[bucket][i].line == line)
      pending[bucket][i].valid = false;
}

void try_victim_prefetch(int set, uint64_t ip) {
  int chosen = -1;
  int best_confidence = 0;
  for (int i = 0; i < VICTIMS_PER_SET; ++i) {
    const VictimRecord &r = victims[set][i];
    if (!r.valid || r.evictor_ip != ip ||
        event_count - r.last_event > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line))
      continue;
    const int confidence = effective_confidence(r);
    if (confidence == 0) continue;
    if (chosen < 0 || confidence > best_confidence ||
        (confidence == best_confidence &&
         r.last_return > victims[set][chosen].last_return)) {
      chosen = i;
      best_confidence = confidence;
    }
  }
  if (chosen < 0) return;

  const uint64_t target = victims[set][chosen].line;
  if (prefetch_line(target << 6, 1) != 0) remember_pending(target);
}
}

void pf_init() {
  std::memset(ways, 0, sizeof(ways));
  std::memset(victims, 0, sizeof(victims));
  std::memset(recent_misses, 0, sizeof(recent_misses));
  std::memset(pending, 0, sizeof(pending));
  event_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)useful_prefetch;
  (void)type;
  ++event_count;
  const uint64_t line = addr >> 6;
  const int set = set_for_line(line);

  observe_return(line);
  const int way = find_way(set, line);
  if (cache_hit) {
    if (way >= 0) ways[set][way].last_use = event_count;
  } else {
    if (way >= 0) ways[set][way].valid = false;
    remember_miss(line, ip);
  }

  // The evictor IP is the trigger: only its learned, returning conflict victims
  // are candidates on this load. There is deliberately no stride fallback.
  try_victim_prefetch(set, ip);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS) return;
  ++event_count;
  const uint64_t line = addr >> 6;
  uint64_t evictor_ip = 0;
  const bool has_evictor = take_miss_ip(line, evictor_ip);
  clear_pending(line);

  if (!prefetch && has_evictor && evicted_addr != 0) {
    const uint64_t victim_line = evicted_addr >> 6;
    record_eviction(set_for_line(victim_line), victim_line, evictor_ip);
  }

  ways[set][way].line = line;
  ways[set][way].valid = true;
  ways[set][way].last_use = event_count;
}