#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 12;
constexpr int IP_ENTRIES = 256;
constexpr int PENDING_ENTRIES = 128;
constexpr uint32_t RECORD_LIFETIME = 65536;
constexpr uint8_t EXACT_CONFIDENCE = 2;
constexpr uint8_t PREFIX4_CONFIDENCE = 4;
constexpr uint8_t PREFIX2_CONFIDENCE = 6;
constexpr int STRIDE_DEGREE = 6;

enum : uint8_t {
  REC_VALID = 1,
  REC_AWAITING = 2,
  REC_REQUESTED = 4,
  REC_PREFETCHED = 8,
  REC_USEFUL = 16
};

// Compact record: line, event age, six two-bit rank codes, confidence, flags.
struct Record {
  uint64_t line;
  uint32_t last_event;
  uint16_t context;
  uint8_t confidence;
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
  uint32_t last_event;
  uint8_t valid;
};

Record records[NUM_SETS][RECORDS_PER_SET];
uint64_t way_lines[NUM_SETS][NUM_WAYS];
uint8_t way_valid[NUM_SETS][NUM_WAYS];
uint8_t way_rank[NUM_SETS][NUM_WAYS];
uint16_t context_signature[NUM_SETS];
uint8_t context_depth[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
Pending pending[PENDING_ENTRIES];
uint32_t event_count;

int set_for_line(uint64_t line) { return static_cast<int>(line % NUM_SETS); }

int find_way(int set, uint64_t line) {
  for (int w = 0; w < NUM_WAYS; ++w)
    if (way_valid[set][w] && way_lines[set][w] == line)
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
  if (way < 0 || way >= NUM_WAYS || !way_valid[set][way])
    return NUM_WAYS;
  return way_rank[set][way];
}

void touch_way(int set, int way) {
  if (way < 0 || way >= NUM_WAYS || !way_valid[set][way])
    return;
  const uint8_t old_rank = way_rank[set][way];
  for (int w = 0; w < NUM_WAYS; ++w)
    if (w != way && way_valid[set][w] && way_rank[set][w] < old_rank)
      ++way_rank[set][w];
  way_rank[set][way] = 0;
}

void install_way(int set, int way, uint64_t line) {
  const bool was_valid = way_valid[set][way] != 0;
  const uint8_t old_rank = way_rank[set][way];
  for (int w = 0; w < NUM_WAYS; ++w) {
    if (w == way || !way_valid[set][w]) continue;
    if (was_valid) {
      // Remove the displaced way from the order, then insert the new line MRU.
      if (way_rank[set][w] > old_rank) --way_rank[set][w];
    }
    if (way_rank[set][w] < NUM_WAYS - 1) ++way_rank[set][w];
  }
  way_lines[set][way] = line;
  way_valid[set][way] = 1;
  way_rank[set][way] = 0;
}

void update_context(int set, int rank) {
  unsigned code = (rank <= 2) ? 0u : (rank <= 5) ? 1u : (rank <= 9) ? 2u : 3u;
  context_signature[set] = static_cast<uint16_t>(
      ((context_signature[set] << 2) | code) & 0x0fff);
  if (context_depth[set] < 6) ++context_depth[set];
}

int allocate_record(int set) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (!(records[set][i].flags & REC_VALID)) return i;
  int victim = 0;
  for (int i = 1; i < RECORDS_PER_SET; ++i)
    if (records[set][i].last_event < records[set][victim].last_event)
      victim = i;
  return victim;
}

bool is_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (pending[i].valid &&
        static_cast<uint32_t>(event_count - pending[i].last_event) > RECORD_LIFETIME)
      pending[i].valid = 0;
    if (pending[i].valid && pending[i].line == line) return true;
  }
  return false;
}

void remember_pending(uint64_t line) {
  int slot = -1;
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (!pending[i].valid) { slot = i; break; }
    if (slot < 0 || pending[i].last_event < pending[slot].last_event) slot = i;
  }
  pending[slot].line = line;
  pending[slot].last_event = event_count;
  pending[slot].valid = 1;
}

void clear_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) pending[i].valid = 0;
}

bool issue_prefetch(uint64_t line) {
  const int set = set_for_line(line);
  if (find_way(set, line) >= 0 || is_pending(line)) return false;
  if (prefetch_line(line << 6, 1) == 0) return false;
  remember_pending(line);
  return true;
}

bool issue_context_prefetch(uint64_t line, int record_index, int set) {
  if (find_way(set, line) >= 0 || is_pending(line)) return false;
  if (prefetch_line(line << 6, 1) == 0) return false;
  remember_pending(line);
  records[set][record_index].flags |= REC_REQUESTED;
  return true;
}

void note_eviction(int set, uint64_t line) {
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
  r.flags &= static_cast<uint8_t>(REC_VALID | REC_AWAITING);
  r.flags |= REC_AWAITING;
  r.last_event = event_count;
}

void train_return(int set, uint64_t line) {
  const int i = find_record(set, line);
  if (i < 0) return;
  Record &r = records[set][i];
  if (!(r.flags & REC_AWAITING) ||
      static_cast<uint32_t>(event_count - r.last_event) > RECORD_LIFETIME)
    return;

  if (r.confidence == 0) {
    r.confidence = 1;
  } else if (r.context == context_signature[set]) {
    if (r.confidence < 7) ++r.confidence;
  } else {
    r.confidence = (r.confidence > 1) ? static_cast<uint8_t>(r.confidence - 2) : 0;
  }
  r.context = context_signature[set];
  r.flags &= static_cast<uint8_t>(~REC_AWAITING);
  r.last_event = event_count;
}

bool try_context_prediction(int set, uint64_t current_line) {
  if (context_depth[set] < 6) return false;
  int exact = -1, prefix4 = -1, prefix2 = -1;
  const uint16_t sig = context_signature[set];
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!(r.flags & REC_VALID) || (r.flags & REC_AWAITING) ||
        r.line == current_line ||
        static_cast<uint32_t>(event_count - r.last_event) > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line))
      continue;

    if (r.confidence >= EXACT_CONFIDENCE && r.context == sig) {
      if (exact < 0 || r.confidence > records[set][exact].confidence ||
          (r.confidence == records[set][exact].confidence &&
           r.last_event > records[set][exact].last_event)) exact = i;
    } else if (r.confidence >= PREFIX4_CONFIDENCE &&
               (r.context & 0x00ff) == (sig & 0x00ff)) {
      if (prefix4 < 0 || r.confidence > records[set][prefix4].confidence ||
          (r.confidence == records[set][prefix4].confidence &&
           r.last_event > records[set][prefix4].last_event)) prefix4 = i;
    } else if (r.confidence >= PREFIX2_CONFIDENCE &&
               (r.context & 0x000f) == (sig & 0x000f)) {
      if (prefix2 < 0 || r.confidence > records[set][prefix2].confidence ||
          (r.confidence == records[set][prefix2].confidence &&
           r.last_event > records[set][prefix2].last_event)) prefix2 = i;
    }
  }
  if (exact >= 0) return issue_context_prefetch(records[set][exact].line, exact, set);
  if (prefix4 >= 0) return issue_context_prefetch(records[set][prefix4].line, prefix4, set);
  if (prefix2 >= 0) return issue_context_prefetch(records[set][prefix2].line, prefix2, set);
  return false;
}

bool try_stride(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip) {
    e = IpEntry{ip, line, 0, 1};
    return false;
  }
  const int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  bool issued = false;
  if (stride != 0 && stride == e.stride) {
    for (int d = 1; d <= STRIDE_DEGREE; ++d) {
      const int64_t target_signed = static_cast<int64_t>(line) + stride * d;
      if (target_signed < 0) break;
      const uint64_t target = static_cast<uint64_t>(target_signed);
      if ((target >> 6) != (line >> 6)) break;
      if (issue_prefetch(target)) issued = true;
    }
  }
  if (stride >= INT32_MIN && stride <= INT32_MAX)
    e.stride = static_cast<int32_t>(stride);
  else
    e.stride = 0;
  e.last_line = line;
  return issued;
}
}

void pf_init() {
  std::memset(records, 0, sizeof(records));
  std::memset(way_lines, 0, sizeof(way_lines));
  std::memset(way_valid, 0, sizeof(way_valid));
  std::memset(way_rank, 0, sizeof(way_rank));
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
  const int rank = (cache_hit && way >= 0) ? access_rank(set, way) : NUM_WAYS;
  update_context(set, rank);

  if (cache_hit && way >= 0) {
    touch_way(set, way);
    if (useful_prefetch) {
      const int ri = find_record(set, line);
      if (ri >= 0 && (records[set][ri].flags & REC_PREFETCHED)) {
        Record &r = records[set][ri];
        r.flags |= REC_USEFUL;
        if (r.confidence < 7) ++r.confidence;
        // A useful return is direct evidence for the context in which it arrived.
        r.context = context_signature[set];
        r.last_event = event_count;
      }
    }
  } else {
    train_return(set, line);
  }

  if (!try_context_prediction(set, line)) try_stride(line, ip);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)prefetch;
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS) return;
  ++event_count;
  const uint64_t line = addr >> 6;
  clear_pending(line);
  if (evicted_addr != 0) note_eviction(set, evicted_addr >> 6);

  const int ri = find_record(set, line);
  if (ri >= 0 && (records[set][ri].flags & REC_REQUESTED)) {
    records[set][ri].flags &= static_cast<uint8_t>(~REC_REQUESTED);
    records[set][ri].flags |= REC_PREFETCHED;
    records[set][ri].flags &= static_cast<uint8_t>(~REC_USEFUL);
  }
  install_way(set, way, line);
}