#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 6;
constexpr int IP_ENTRIES = 128;
constexpr int PENDING_ENTRIES = 128;
constexpr int STRIDE_DEGREE = 12;
constexpr uint32_t RECORD_LIFETIME = 16384;
constexpr uint32_t PENDING_LIFETIME = 512;
constexpr uint8_t EXACT_CONFIDENCE = 2;
constexpr uint8_t SUFFIX_CONFIDENCE = 3;
constexpr uint16_t SUFFIX_MASK = 0x0fff; // Four 3-bit rank symbols.

enum : uint8_t {
  REC_VALID = 1,
  REC_AWAITING = 2,
  REC_REQUESTED = 4,
  REC_PREFETCHED = 8
};
enum : uint8_t { WAY_VALID = 1, WAY_PREFETCHED = 2, WAY_USEFUL = 4 };

struct Record {
  uint64_t line;
  uint32_t stamp;
  uint32_t context;
  uint8_t confidence;
  uint8_t flags;
};
struct WayState {
  uint64_t line;
  uint64_t last_use;
  uint8_t flags;
};
struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t valid;
};
struct Pending {
  uint64_t line;
  uint32_t stamp;
  uint8_t valid;
};

Record records[NUM_SETS][RECORDS_PER_SET];
WayState ways[NUM_SETS][NUM_WAYS];
uint32_t context_signature[NUM_SETS];
uint8_t context_depth[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
Pending pending[PENDING_ENTRIES];
uint64_t event_count;

int set_for_line(uint64_t line) { return static_cast<int>(line % NUM_SETS); }
uint32_t now32() { return static_cast<uint32_t>(event_count); }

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

// Encode coarse LRU position; a miss has its own symbol. Six symbols fit in
// the 18-bit rolling signature, while SUFFIX_MASK selects the last four.
unsigned rank_symbol(int rank) {
  if (rank >= NUM_WAYS) return 4u;
  if (rank <= 1) return 0u;
  if (rank <= 4) return 1u;
  if (rank <= 8) return 2u;
  return 3u;
}

void append_context(int set, int rank) {
  context_signature[set] =
      ((context_signature[set] << 3) | rank_symbol(rank)) & 0x3ffffu;
  if (context_depth[set] < 6) ++context_depth[set];
}

int allocate_record(int set) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (!(records[set][i].flags & REC_VALID)) return i;

  // Retain records with stronger repeated-return evidence; age breaks ties.
  int victim = 0;
  for (int i = 1; i < RECORDS_PER_SET; ++i) {
    const uint32_t age_i = now32() - records[set][i].stamp;
    const uint32_t age_v = now32() - records[set][victim].stamp;
    const int value_i = static_cast<int>(records[set][i].confidence) * 4096 -
                        static_cast<int>(std::min<uint32_t>(age_i, 4095));
    const int value_v = static_cast<int>(records[set][victim].confidence) * 4096 -
                        static_cast<int>(std::min<uint32_t>(age_v, 4095));
    if (value_i < value_v) victim = i;
  }
  return victim;
}

bool is_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (pending[i].valid && now32() - pending[i].stamp > PENDING_LIFETIME)
      pending[i].valid = 0;
    if (pending[i].valid && pending[i].line == line) return true;
  }
  return false;
}

void remember_pending(uint64_t line) {
  int slot = -1;
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (!pending[i].valid) { slot = i; break; }
    if (slot < 0 || now32() - pending[i].stamp > now32() - pending[slot].stamp)
      slot = i;
  }
  pending[slot].line = line;
  pending[slot].stamp = now32();
  pending[slot].valid = 1;
}

void clear_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) pending[i].valid = 0;
}

int submit_candidate(uint64_t line, int record_index) {
  const int set = set_for_line(line);
  if (find_way(set, line) >= 0 || is_pending(line)) return 0;
  if (prefetch_line(line << 6, 1) == 0) return -1;
  remember_pending(line);
  if (record_index >= 0)
    records[set][record_index].flags |= REC_REQUESTED;
  return 1;
}

void note_eviction(int set, uint64_t line) {
  const int way = find_way(set, line);
  if (way >= 0) {
    // A prefetched line evicted without a useful demand hit is weak evidence.
    if ((ways[set][way].flags & WAY_PREFETCHED) &&
        !(ways[set][way].flags & WAY_USEFUL)) {
      const int old = find_record(set, line);
      if (old >= 0)
        records[set][old].confidence =
            records[set][old].confidence > 1
                ? static_cast<uint8_t>(records[set][old].confidence - 2)
                : 0;
    }
    ways[set][way].flags = 0;
  }

  int i = find_record(set, line);
  if (i < 0) i = allocate_record(set);
  Record &r = records[set][i];
  r.line = line;
  r.stamp = now32();
  r.flags = static_cast<uint8_t>((r.flags | REC_VALID | REC_AWAITING) &
                                 ~(REC_REQUESTED | REC_PREFETCHED));
}

// Train with the set history preceding the returning access. Including the
// miss itself would make the learned signature harder to match before a
// future access and would leak the outcome into the predictor's input.
void train_return(int set, uint64_t line, uint32_t prior_context) {
  const int i = find_record(set, line);
  if (i < 0) return;
  Record &r = records[set][i];
  if (!(r.flags & REC_AWAITING) || now32() - r.stamp > RECORD_LIFETIME) return;

  if (r.confidence == 0) {
    r.confidence = 1;
  } else if (r.context == prior_context) {
    r.confidence = static_cast<uint8_t>(std::min<int>(7, r.confidence + 2));
  } else if ((r.context & SUFFIX_MASK) == (prior_context & SUFFIX_MASK)) {
    r.confidence = static_cast<uint8_t>(std::min<int>(7, r.confidence + 1));
  } else {
    r.confidence = r.confidence > 1
                       ? static_cast<uint8_t>(r.confidence - 2)
                       : 0;
  }
  r.context = prior_context;
  r.flags = static_cast<uint8_t>(r.flags & ~REC_AWAITING);
  r.stamp = now32();
}

int find_context_candidate(int set, uint64_t current_line,
                           uint32_t prior_context) {
  if (context_depth[set] < 4) return -1;
  int exact = -1;
  int suffix = -1;
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!(r.flags & REC_VALID) || (r.flags & (REC_AWAITING | REC_REQUESTED)) ||
        r.line == current_line || now32() - r.stamp > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line))
      continue;

    if (r.confidence >= EXACT_CONFIDENCE && r.context == prior_context) {
      if (exact < 0 || r.confidence > records[set][exact].confidence ||
          (r.confidence == records[set][exact].confidence &&
           now32() - r.stamp < now32() - records[set][exact].stamp))
        exact = i;
    } else if (r.confidence >= SUFFIX_CONFIDENCE &&
               (r.context & SUFFIX_MASK) == (prior_context & SUFFIX_MASK)) {
      if (suffix < 0 || r.confidence > records[set][suffix].confidence ||
          (r.confidence == records[set][suffix].confidence &&
           now32() - r.stamp < now32() - records[set][suffix].stamp))
        suffix = i;
    }
  }
  return exact >= 0 ? exact : suffix;
}

void update_stride_history(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.valid = 1;
    return;
  }
  const int64_t d = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (d != 0) e.stride = d;
  e.last_line = line;
}

void try_stride_candidates(uint64_t line, uint64_t ip) {
  const IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip || e.stride == 0) return;
  for (int d = 1; d <= STRIDE_DEGREE; ++d) {
    const int64_t target_signed = static_cast<int64_t>(line) + e.stride * d;
    if (target_signed < 0) break;
    const uint64_t target = static_cast<uint64_t>(target_signed);
    if ((target >> 6) != (line >> 6)) break;
    if (submit_candidate(target, -1) < 0) break;
  }
}
} // namespace

void pf_init() {
  std::memset(records, 0, sizeof(records));
  std::memset(ways, 0, sizeof(ways));
  std::memset(context_signature, 0, sizeof(context_signature));
  std::memset(context_depth, 0, sizeof(context_depth));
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
  const int rank = cache_hit && way >= 0 ? access_rank(set, way) : NUM_WAYS;
  const uint32_t prior_context = context_signature[set];
  const uint8_t prior_depth = context_depth[set];

  if (cache_hit && way >= 0) {
    ways[set][way].last_use = event_count;
    if (useful_prefetch && (ways[set][way].flags & WAY_PREFETCHED)) {
      ways[set][way].flags |= WAY_USEFUL;
      const int ri = find_record(set, line);
      if (ri >= 0)
        records[set][ri].confidence = static_cast<uint8_t>(
            std::min<int>(7, records[set][ri].confidence + 1));
    }
  } else {
    train_return(set, line, prior_context);
  }

  // A return-context match is the primary choice. PC stride remains a
  // fallback when this set-history signal has no eligible prediction.
  const int ri = find_context_candidate(set, line, prior_context);
  if (ri >= 0)
    submit_candidate(records[set][ri].line, ri);
  else
    try_stride_candidates(line, ip);

  update_stride_history(line, ip);
  (void)prior_depth;
  append_context(set, rank);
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
    if (prefetch) records[set][ri].flags |= REC_PREFETCHED;
  }
  ways[set][way].line = line;
  ways[set][way].last_use = event_count;
  ways[set][way].flags = static_cast<uint8_t>(WAY_VALID |
      (prefetch ? WAY_PREFETCHED : 0));
}