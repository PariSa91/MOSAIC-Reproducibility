#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 16;
constexpr int IP_ENTRIES = 1024;
constexpr int PENDING_ENTRIES = 512;
constexpr uint64_t RECORD_LIFETIME = 65536;
constexpr uint8_t EXACT_CONFIDENCE = 2;
constexpr uint8_t PREFIX_CONFIDENCE = 4;
constexpr int STRIDE_DEGREE = 6;

enum class ContextResult { NoMatch, Issued, Refused };

struct Record {
  uint64_t line;
  uint64_t last_event;
  uint16_t context;
  uint8_t confidence;
  bool valid;
  bool awaiting_return;
  bool context_request_issued;
  bool context_prefetched;
  bool context_useful;
};
struct WayState { uint64_t line, last_use; bool valid; };
struct IpEntry { uint64_t tag, last_line; int64_t stride; bool valid; };
struct Pending { uint64_t line, last_event; bool valid; };

Record records[NUM_SETS][RECORDS_PER_SET];
WayState ways[NUM_SETS][NUM_WAYS];
uint16_t context_signature[NUM_SETS];
uint8_t context_depth[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
Pending pending[PENDING_ENTRIES];
uint64_t event_count;

int set_for_line(uint64_t line) { return static_cast<int>(line % NUM_SETS); }

int find_way(int set, uint64_t line) {
  for (int w = 0; w < NUM_WAYS; ++w)
    if (ways[set][w].valid && ways[set][w].line == line) return w;
  return -1;
}
int find_record(int set, uint64_t line) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (records[set][i].valid && records[set][i].line == line) return i;
  return -1;
}
int access_rank(int set, int way) {
  if (way < 0 || way >= NUM_WAYS || !ways[set][way].valid) return NUM_WAYS;
  int rank = 0;
  for (int w = 0; w < NUM_WAYS; ++w)
    if (w != way && ways[set][w].valid &&
        ways[set][w].last_use > ways[set][way].last_use) ++rank;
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
    if (!records[set][i].valid) return i;
  int victim = 0;
  for (int i = 1; i < RECORDS_PER_SET; ++i)
    if (records[set][i].last_event < records[set][victim].last_event) victim = i;
  return victim;
}
bool is_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (pending[i].valid && event_count - pending[i].last_event > RECORD_LIFETIME)
      pending[i].valid = false;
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
  pending[slot] = Pending{line, event_count, true};
}
void clear_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) pending[i].valid = false;
}

// 1 means accepted, 0 means already resident/pending, -1 means refused.
int issue_prefetch(uint64_t line) {
  const int set = set_for_line(line);
  if (find_way(set, line) >= 0 || is_pending(line)) return 0;
  if (prefetch_line(line << 6, 1) == 0) return -1;
  remember_pending(line);
  return 1;
}
void note_eviction(int set, uint64_t line) {
  int i = find_record(set, line);
  if (i < 0) {
    i = allocate_record(set);
    records[set][i] = Record{};
    records[set][i].valid = true;
    records[set][i].line = line;
  }
  Record &r = records[set][i];
  if (r.context_prefetched && !r.context_useful) {
    r.confidence = (r.confidence > 2) ? static_cast<uint8_t>(r.confidence - 2) : 0;
  }
  r.context_prefetched = false;
  r.context_useful = false;
  r.context_request_issued = false;
  r.awaiting_return = true;
  r.last_event = event_count;
}
void train_return(int set, uint64_t line) {
  const int i = find_record(set, line);
  if (i < 0) return;
  Record &r = records[set][i];
  if (!r.awaiting_return || event_count - r.last_event > RECORD_LIFETIME) return;
  if (r.confidence == 0) r.confidence = 1;
  else if (r.context == context_signature[set]) {
    if (r.confidence < 7) ++r.confidence;
  } else {
    r.confidence = (r.confidence > 1) ? static_cast<uint8_t>(r.confidence - 2) : 0;
  }
  r.context = context_signature[set];
  r.awaiting_return = false;
  r.last_event = event_count;
}
ContextResult try_context_prediction(int set, uint64_t current_line) {
  if (context_depth[set] < 6) return ContextResult::NoMatch;
  int exact = -1, prefix = -1;
  const uint16_t sig = context_signature[set];
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!r.valid || r.awaiting_return || r.line == current_line ||
        event_count - r.last_event > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line)) continue;
    if (r.confidence >= EXACT_CONFIDENCE && r.context == sig) {
      if (exact < 0 || r.confidence > records[set][exact].confidence ||
          (r.confidence == records[set][exact].confidence &&
           r.last_event > records[set][exact].last_event)) exact = i;
    } else if (r.confidence >= PREFIX_CONFIDENCE &&
               (r.context & 0x00ff) == (sig & 0x00ff)) {
      if (prefix < 0 || r.confidence > records[set][prefix].confidence ||
          (r.confidence == records[set][prefix].confidence &&
           r.last_event > records[set][prefix].last_event)) prefix = i;
    }
  }
  const int chosen = exact >= 0 ? exact : prefix;
  if (chosen < 0) return ContextResult::NoMatch;
  const uint64_t target = records[set][chosen].line;
  if (prefetch_line(target << 6, 1) == 0) return ContextResult::Refused;
  remember_pending(target);
  records[set][chosen].context_request_issued = true;
  return ContextResult::Issued;
}
void try_stride(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip) { e = IpEntry{ip, line, 0, true}; return; }
  const int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (stride != 0 && stride == e.stride) {
    for (int d = 1; d <= STRIDE_DEGREE; ++d) {
      const int64_t signed_target = static_cast<int64_t>(line) + stride * d;
      if (signed_target < 0) break;
      const uint64_t target = static_cast<uint64_t>(signed_target);
      if ((target >> 6) != (line >> 6)) break;
      if (issue_prefetch(target) < 0) break;
    }
  }
  if (stride != 0) e.stride = stride;
  e.last_line = line;
}
}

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
  const int rank = (cache_hit && way >= 0) ? access_rank(set, way) : NUM_WAYS;
  update_context(set, rank);
  if (cache_hit && way >= 0) {
    ways[set][way].last_use = event_count;
    if (useful_prefetch) {
      const int ri = find_record(set, line);
      if (ri >= 0 && records[set][ri].context_prefetched) {
        Record &r = records[set][ri];
        r.context_useful = true;
        if (r.confidence < 7) ++r.confidence;
        r.last_event = event_count;
      }
    }
  } else {
    train_return(set, line);
  }
  const ContextResult result = try_context_prediction(set, line);
  // A matched context that was refused is not replaced by a burst of fallback requests.
  if (result == ContextResult::NoMatch) try_stride(line, ip);
}
void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS) return;
  ++event_count;
  const uint64_t line = addr >> 6;
  clear_pending(line);
  if (evicted_addr != 0) note_eviction(set, evicted_addr >> 6);
  const int ri = find_record(set, line);
  if (ri >= 0 && records[set][ri].context_request_issued) {
    records[set][ri].context_request_issued = false;
    if (prefetch) {
      records[set][ri].context_prefetched = true;
      records[set][ri].context_useful = false;
    }
  }
  ways[set][way].line = line;
  ways[set][way].valid = true;
  ways[set][way].last_use = event_count;
}