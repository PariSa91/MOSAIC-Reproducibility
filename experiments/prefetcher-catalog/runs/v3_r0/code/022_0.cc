#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 6;
constexpr int IP_ENTRIES = 128;
constexpr int PENDING_ENTRIES = 128;
constexpr int STRIDE_DEGREE = 6;
constexpr uint16_t RECORD_LIFETIME = 16384;
constexpr uint16_t PENDING_LIFETIME = 512;
constexpr uint8_t EXACT_CONFIDENCE = 2;
constexpr uint8_t PREFIX_CONFIDENCE = 4;

enum : uint8_t {
  REC_VALID = 1,
  REC_AWAITING = 2,
  REC_REQUESTED = 4,
  REC_PREFETCHED = 8,
  REC_USEFUL = 16
};
enum : uint8_t { WAY_VALID = 1, WAY_PREFETCHED = 2, WAY_USEFUL = 4 };

struct Record {
  uint64_t line;
  uint16_t stamp;
  uint16_t context;
  uint8_t confidence;
  uint8_t flags;
};
struct WayState {
  uint64_t line;
  uint32_t last_use;
  uint8_t flags;
};
struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t valid;
};
struct Pending {
  uint64_t line;
  uint16_t stamp;
  uint8_t valid;
};

Record records[NUM_SETS][RECORDS_PER_SET];
WayState ways[NUM_SETS][NUM_WAYS];
uint64_t shadow_lru[NUM_SETS][NUM_WAYS];
uint8_t shadow_count[NUM_SETS];
uint16_t context_signature[NUM_SETS];
uint8_t context_depth[NUM_SETS];
int8_t counterfactual[NUM_SETS];
uint8_t useful_recent[NUM_SETS];
uint8_t unused_recent[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
Pending pending[PENDING_ENTRIES];
uint32_t event_count;

int set_for_line(uint64_t line) { return static_cast<int>(line % NUM_SETS); }
uint16_t now16() { return static_cast<uint16_t>(event_count); }

int find_way(int set, uint64_t line) {
  for (int w = 0; w < NUM_WAYS; ++w)
    if ((ways[set][w].flags & WAY_VALID) && ways[set][w].line == line)
      return w;
  return -1;
}
int find_record(int set, uint64_t line) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if ((records[set][i].flags & REC_VALID) && records[set][i].line == line)
      return i;
  return -1;
}
int find_shadow(int set, uint64_t line) {
  for (int i = 0; i < shadow_count[set]; ++i)
    if (shadow_lru[set][i] == line) return i;
  return -1;
}
void update_shadow(int set, uint64_t line, int index) {
  if (index >= 0) {
    for (int i = index; i > 0; --i) shadow_lru[set][i] = shadow_lru[set][i - 1];
    shadow_lru[set][0] = line;
    return;
  }
  int count = shadow_count[set];
  if (count < NUM_WAYS) ++shadow_count[set];
  else count = NUM_WAYS - 1;
  for (int i = count; i > 0; --i) shadow_lru[set][i] = shadow_lru[set][i - 1];
  shadow_lru[set][0] = line;
}
int access_rank(int set, int way) {
  if (way < 0 || way >= NUM_WAYS || !(ways[set][way].flags & WAY_VALID))
    return NUM_WAYS;
  int rank = 0;
  for (int w = 0; w < NUM_WAYS; ++w)
    if (w != way && (ways[set][w].flags & WAY_VALID) &&
        ways[set][w].last_use > ways[set][way].last_use)
      ++rank;
  return rank;
}
void update_context(int set, int rank) {
  unsigned code = rank <= 2 ? 0 : (rank <= 5 ? 1 : (rank <= 9 ? 2 : 3));
  context_signature[set] = static_cast<uint16_t>(
      ((context_signature[set] << 2) | code) & 0x0fff);
  if (context_depth[set] < 6) ++context_depth[set];
}
int allocate_record(int set) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (!(records[set][i].flags & REC_VALID)) return i;
  int victim = 0;
  for (int i = 1; i < RECORDS_PER_SET; ++i)
    if (static_cast<uint16_t>(now16() - records[set][i].stamp) >
        static_cast<uint16_t>(now16() - records[set][victim].stamp)) victim = i;
  return victim;
}
bool is_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (pending[i].valid &&
        static_cast<uint16_t>(now16() - pending[i].stamp) > PENDING_LIFETIME)
      pending[i].valid = 0;
    if (pending[i].valid && pending[i].line == line) return true;
  }
  return false;
}
void remember_pending(uint64_t line) {
  int slot = -1;
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (!pending[i].valid) { slot = i; break; }
    if (slot < 0 || static_cast<uint16_t>(now16() - pending[i].stamp) >
                    static_cast<uint16_t>(now16() - pending[slot].stamp)) slot = i;
  }
  pending[slot].line = line;
  pending[slot].stamp = now16();
  pending[slot].valid = 1;
}
void clear_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) pending[i].valid = 0;
}
void bump_counterfactual(int set, int delta) {
  int v = static_cast<int>(counterfactual[set]) + delta;
  if (v > 15) v = 15;
  if (v < -15) v = -15;
  counterfactual[set] = static_cast<int8_t>(v);
}
void count_useful(int set) {
  if (useful_recent[set] < 15) ++useful_recent[set];
  if (useful_recent[set] + unused_recent[set] >= 24) {
    useful_recent[set] >>= 1;
    unused_recent[set] >>= 1;
  }
}
void count_unused(int set) {
  if (unused_recent[set] < 15) ++unused_recent[set];
  bump_counterfactual(set, -1);
  if (useful_recent[set] + unused_recent[set] >= 24) {
    useful_recent[set] >>= 1;
    unused_recent[set] >>= 1;
  }
}

// Net score combines real-vs-shadow demand outcomes with recent prefetch outcomes.
// A neutral, untrained set admits into L1; mildly negative sets use L2-only.
int placement_for_set(int set) {
  const int score = static_cast<int>(counterfactual[set]) +
                    (static_cast<int>(useful_recent[set]) -
                     static_cast<int>(unused_recent[set])) / 2;
  if (score >= 0) return 1;
  if (score >= -3) return 0;
  return -1;
}

// Return 1 accepted, 0 already resident/pending, -1 refused, -2 policy suppressed.
int submit_candidate(uint64_t line, int context_record) {
  const int set = set_for_line(line);
  if (find_way(set, line) >= 0 || is_pending(line)) return 0;
  const int placement = placement_for_set(set);
  if (placement < 0) return -2;
  if (prefetch_line(line << 6, placement) == 0) return -1;
  remember_pending(line);
  if (placement == 1 && context_record >= 0)
    records[set][context_record].flags |= REC_REQUESTED;
  return 1;
}

void note_eviction(int set, uint64_t line) {
  const int w = find_way(set, line);
  if (w >= 0) {
    if ((ways[set][w].flags & WAY_PREFETCHED) &&
        !(ways[set][w].flags & WAY_USEFUL)) count_unused(set);
    ways[set][w].flags = 0;
  }
  int i = find_record(set, line);
  if (i < 0) {
    i = allocate_record(set);
    records[set][i] = Record{};
    records[set][i].line = line;
    records[set][i].flags = REC_VALID;
  }
  Record &r = records[set][i];
  if ((r.flags & REC_PREFETCHED) && !(r.flags & REC_USEFUL) && r.confidence > 0)
    --r.confidence;
  r.flags = static_cast<uint8_t>((r.flags | REC_VALID | REC_AWAITING) &
                                ~(REC_REQUESTED | REC_PREFETCHED | REC_USEFUL));
  r.stamp = now16();
}
void train_return(int set, uint64_t line) {
  const int i = find_record(set, line);
  if (i < 0) return;
  Record &r = records[set][i];
  if (!(r.flags & REC_AWAITING) ||
      static_cast<uint16_t>(now16() - r.stamp) > RECORD_LIFETIME) return;
  if (r.confidence == 0) r.confidence = 1;
  else if (r.context == context_signature[set]) {
    if (r.confidence < 7) ++r.confidence;
  } else {
    r.confidence = r.confidence > 1 ? static_cast<uint8_t>(r.confidence - 2) : 0;
  }
  r.context = context_signature[set];
  r.flags = static_cast<uint8_t>(r.flags & ~REC_AWAITING);
  r.stamp = now16();
}

// Finds the best context-matched return candidate. A match is distinct from
// no match so a refused or policy-suppressed context request does not trigger stride.
int find_context_candidate(int set, uint64_t current_line) {
  if (context_depth[set] < 6) return -1;
  int exact = -1, prefix = -1;
  const uint16_t sig = context_signature[set];
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!(r.flags & REC_VALID) || (r.flags & REC_AWAITING) ||
        r.line == current_line ||
        static_cast<uint16_t>(now16() - r.stamp) > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line)) continue;
    if (r.confidence >= EXACT_CONFIDENCE && r.context == sig) {
      if (exact < 0 || r.confidence > records[set][exact].confidence ||
          (r.confidence == records[set][exact].confidence &&
           r.stamp > records[set][exact].stamp)) exact = i;
    } else if (r.confidence >= PREFIX_CONFIDENCE &&
               (r.context & 0x00ff) == (sig & 0x00ff)) {
      if (prefix < 0 || r.confidence > records[set][prefix].confidence ||
          (r.confidence == records[set][prefix].confidence &&
           r.stamp > records[set][prefix].stamp)) prefix = i;
    }
  }
  return exact >= 0 ? exact : prefix;
}

void update_stride_history(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip) {
    e.tag = ip; e.last_line = line; e.stride = 0; e.valid = 1; return;
  }
  const int64_t d = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (d != 0 && d >= -2147483647LL && d <= 2147483647LL)
    e.stride = static_cast<int32_t>(d);
  e.last_line = line;
}
void try_stride_candidates(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip || e.stride == 0) return;
  const int64_t stride = e.stride;
  for (int d = 1; d <= STRIDE_DEGREE; ++d) {
    const int64_t target_signed = static_cast<int64_t>(line) + stride * d;
    if (target_signed < 0) break;
    const uint64_t target = static_cast<uint64_t>(target_signed);
    if ((target >> 6) != (line >> 6)) break;
    const int result = submit_candidate(target, -1);
    if (result == -1) break;
  }
}
}

void pf_init() {
  std::memset(records, 0, sizeof(records));
  std::memset(ways, 0, sizeof(ways));
  std::memset(shadow_lru, 0, sizeof(shadow_lru));
  std::memset(shadow_count, 0, sizeof(shadow_count));
  std::memset(context_signature, 0, sizeof(context_signature));
  std::memset(context_depth, 0, sizeof(context_depth));
  std::memset(counterfactual, 0, sizeof(counterfactual));
  std::memset(useful_recent, 0, sizeof(useful_recent));
  std::memset(unused_recent, 0, sizeof(unused_recent));
  std::memset(ip_table, 0, sizeof(ip_table));
  std::memset(pending, 0, sizeof(pending));
  event_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++event_count;
  const uint64_t line = addr >> 6;
  const int set = set_for_line(line);
  const int way = find_way(set, line);
  const int rank = (cache_hit && way >= 0) ? access_rank(set, way) : NUM_WAYS;
  const int shadow_index = find_shadow(set, line);
  const bool shadow_hit = shadow_index >= 0;

  // Compare the actual demand result with the demand-only counterfactual model.
  if (shadow_hit && !cache_hit) bump_counterfactual(set, -1);
  else if (!shadow_hit && cache_hit) bump_counterfactual(set, 1);
  update_shadow(set, line, shadow_index);
  update_context(set, rank);

  if (cache_hit && way >= 0) {
    ways[set][way].last_use = event_count;
    if (useful_prefetch) {
      if (ways[set][way].flags & WAY_PREFETCHED) {
        ways[set][way].flags |= WAY_USEFUL;
        count_useful(set);
      }
      const int ri = find_record(set, line);
      if (ri >= 0 && (records[set][ri].flags & REC_PREFETCHED)) {
        records[set][ri].flags |= REC_USEFUL;
        if (records[set][ri].confidence < 7) ++records[set][ri].confidence;
      }
    }
  } else {
    train_return(set, line);
  }

  // Keep the stride history current regardless of which candidate source wins.
  update_stride_history(line, ip);
  const int ri = find_context_candidate(set, line);
  if (ri >= 0) {
    // A matched context owns arbitration even when admission or the queue rejects it.
    submit_candidate(records[set][ri].line, ri);
  } else {
    try_stride_candidates(line, ip);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS) return;
  ++event_count;
  const uint64_t line = addr >> 6;
  clear_pending(line);
  if (evicted_addr != 0) note_eviction(set, evicted_addr >> 6);

  const int ri = find_record(set, line);
  if (ri >= 0 && (records[set][ri].flags & REC_REQUESTED)) {
    records[set][ri].flags = static_cast<uint8_t>(records[set][ri].flags & ~REC_REQUESTED);
    if (prefetch) {
      records[set][ri].flags |= REC_PREFETCHED;
      records[set][ri].flags &= static_cast<uint8_t>(~REC_USEFUL);
    }
  }
  ways[set][way].line = line;
  ways[set][way].last_use = event_count;
  ways[set][way].flags = static_cast<uint8_t>(WAY_VALID | (prefetch ? WAY_PREFETCHED : 0));
}