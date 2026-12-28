#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 16;
constexpr int CONTEXTS_PER_RECORD = 2;
constexpr int VICTIMS_PER_SET = 24;
constexpr int IP_ENTRIES = 1024;
constexpr int PENDING_BUCKETS = 256;
constexpr int PENDING_WAYS = 4;
constexpr uint64_t RECORD_LIFETIME = 65536;
constexpr uint64_t VICTIM_RETURN_WINDOW = 8192;
constexpr uint8_t EXACT_CONFIDENCE = 2;
constexpr uint8_t PREFIX_CONFIDENCE = 4;
constexpr int STRIDE_DEGREE = 6;

enum class ContextResult { NoMatch, Issued, Refused };

struct Record {
  uint64_t line;
  uint64_t last_event;
  uint64_t context_time[CONTEXTS_PER_RECORD];
  uint16_t context[CONTEXTS_PER_RECORD];
  uint8_t confidence[CONTEXTS_PER_RECORD];
  uint8_t issued_slot;
  bool valid;
  bool awaiting_return;
  bool context_request_issued;
  bool context_prefetched;
  bool context_useful;
};
struct WayState { uint64_t line, last_use; bool valid; };
struct IpEntry {
  uint64_t tag, last_line;
  int64_t stride;
  uint8_t confidence;
  bool valid;
};
struct VictimEntry {
  uint64_t line;
  uint64_t evicted_at;
  uint8_t value;
  bool valid;
  bool awaiting_return;
};
struct Pending { uint64_t line, last_event; bool valid; };

Record records[NUM_SETS][RECORDS_PER_SET];
WayState ways[NUM_SETS][NUM_WAYS];
uint16_t context_signature[NUM_SETS];
uint8_t context_depth[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
VictimEntry victims[NUM_SETS][VICTIMS_PER_SET];
uint8_t shadow_price[NUM_SETS];
Pending pending[PENDING_BUCKETS][PENDING_WAYS];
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
int find_victim(int set, uint64_t line) {
  for (int i = 0; i < VICTIMS_PER_SET; ++i)
    if (victims[set][i].valid && victims[set][i].line == line) return i;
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
  const unsigned code = rank <= 2 ? 0 : (rank <= 5 ? 1 : (rank <= 9 ? 2 : 3));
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
int allocate_victim(int set) {
  for (int i = 0; i < VICTIMS_PER_SET; ++i)
    if (!victims[set][i].valid) return i;
  int oldest = 0;
  for (int i = 1; i < VICTIMS_PER_SET; ++i)
    if (victims[set][i].evicted_at < victims[set][oldest].evicted_at) oldest = i;
  return oldest;
}

int pending_bucket(uint64_t line) { return static_cast<int>(line % PENDING_BUCKETS); }
bool is_pending(uint64_t line) {
  const int b = pending_bucket(line);
  for (int i = 0; i < PENDING_WAYS; ++i) {
    Pending &p = pending[b][i];
    if (p.valid && event_count - p.last_event > RECORD_LIFETIME) p.valid = false;
    if (p.valid && p.line == line) return true;
  }
  return false;
}
void remember_pending(uint64_t line) {
  const int b = pending_bucket(line);
  int slot = -1;
  for (int i = 0; i < PENDING_WAYS; ++i) {
    if (!pending[b][i].valid) { slot = i; break; }
    if (slot < 0 || pending[b][i].last_event < pending[b][slot].last_event) slot = i;
  }
  pending[b][slot] = Pending{line, event_count, true};
}
void clear_pending(uint64_t line) {
  const int b = pending_bucket(line);
  for (int i = 0; i < PENDING_WAYS; ++i)
    if (pending[b][i].valid && pending[b][i].line == line) pending[b][i].valid = false;
}

void decay_victim_records(int set) {
  for (int i = 0; i < VICTIMS_PER_SET; ++i) {
    VictimEntry &v = victims[set][i];
    if (v.valid && v.awaiting_return && event_count - v.evicted_at > VICTIM_RETURN_WINDOW) {
      v.awaiting_return = false;
      if (v.value > 0) --v.value;
      if (shadow_price[set] > 0) --shadow_price[set];
    }
  }
}
void observe_demand_return(int set, uint64_t line) {
  decay_victim_records(set);
  const int i = find_victim(set, line);
  if (i < 0) return;
  VictimEntry &v = victims[set][i];
  if (!v.awaiting_return) return;
  v.awaiting_return = false;
  if (v.value < 7) v.value = static_cast<uint8_t>(v.value + 2 > 7 ? 7 : v.value + 2);
  if (shadow_price[set] < 7) ++shadow_price[set];
}
void note_eviction(int set, uint64_t line) {
  decay_victim_records(set);
  int vi = find_victim(set, line);
  if (vi < 0) vi = allocate_victim(set);
  VictimEntry &v = victims[set][vi];
  v.line = line;
  v.evicted_at = event_count;
  v.valid = true;
  v.awaiting_return = true;

  int ri = find_record(set, line);
  if (ri < 0) {
    ri = allocate_record(set);
    records[set][ri] = Record{};
    records[set][ri].valid = true;
    records[set][ri].line = line;
  }
  Record &r = records[set][ri];
  if (r.context_prefetched && !r.context_useful && r.issued_slot < CONTEXTS_PER_RECORD &&
      r.confidence[r.issued_slot] > 0)
    --r.confidence[r.issued_slot];
  r.context_prefetched = false;
  r.context_useful = false;
  r.context_request_issued = false;
  r.awaiting_return = true;
  r.last_event = event_count;
}

int choose_context_slot(Record &r) {
  int slot = -1;
  for (int i = 0; i < CONTEXTS_PER_RECORD; ++i) {
    if (r.confidence[i] != 0 && event_count - r.context_time[i] <= RECORD_LIFETIME &&
        r.context[i] == context_signature[set_for_line(r.line)])
      return i;
    if (slot < 0 || r.confidence[i] < r.confidence[slot] ||
        (r.confidence[i] == r.confidence[slot] &&
         r.context_time[i] < r.context_time[slot])) slot = i;
  }
  return slot;
}
void train_return_context(int set, uint64_t line) {
  const int i = find_record(set, line);
  if (i < 0) return;
  Record &r = records[set][i];
  if (!r.awaiting_return || event_count - r.last_event > RECORD_LIFETIME) return;

  int slot = -1;
  for (int j = 0; j < CONTEXTS_PER_RECORD; ++j) {
    if (r.confidence[j] != 0 && event_count - r.context_time[j] <= RECORD_LIFETIME &&
        r.context[j] == context_signature[set]) {
      slot = j;
      break;
    }
  }
  if (slot < 0) {
    // Prefer a free or expired slot; otherwise replace the weakest, oldest mode.
    for (int j = 0; j < CONTEXTS_PER_RECORD; ++j) {
      if (r.confidence[j] == 0 || event_count - r.context_time[j] > RECORD_LIFETIME) {
        slot = j;
        break;
      }
    }
    if (slot < 0) {
      slot = 0;
      if (r.confidence[1] < r.confidence[0] ||
          (r.confidence[1] == r.confidence[0] && r.context_time[1] < r.context_time[0]))
        slot = 1;
    }
    r.context[slot] = context_signature[set];
    r.confidence[slot] = 1;
  } else if (r.confidence[slot] < 7) {
    ++r.confidence[slot];
  }
  r.context_time[slot] = event_count;
  r.awaiting_return = false;
  r.last_event = event_count;
}

int predicted_victim_cost(int set) {
  decay_victim_records(set);
  int lru = -1;
  for (int w = 0; w < NUM_WAYS; ++w) {
    if (ways[set][w].valid &&
        (lru < 0 || ways[set][w].last_use < ways[set][lru].last_use)) lru = w;
  }
  int cost = shadow_price[set];
  if (lru >= 0) {
    const int vi = find_victim(set, ways[set][lru].line);
    if (vi >= 0 && victims[set][vi].value > cost) cost = victims[set][vi].value;
  }
  if (cost == 0) cost = 1;
  return cost;
}

int issue_candidate(uint64_t line, int benefit, bool context_source,
                    int record_index, int context_slot) {
  const int target_set = set_for_line(line);
  if (find_way(target_set, line) >= 0 || is_pending(line)) return 0;
  const int victim_cost = predicted_victim_cost(target_set);
  const int fill_l1 = benefit > victim_cost ? 1 : 0;
  if (prefetch_line(line << 6, fill_l1) == 0) return -1;
  remember_pending(line);
  if (context_source && fill_l1 && record_index >= 0 && context_slot >= 0) {
    records[target_set][record_index].context_request_issued = true;
    records[target_set][record_index].issued_slot = static_cast<uint8_t>(context_slot);
  }
  return 1;
}

ContextResult try_context_prediction(int set, uint64_t current_line) {
  if (context_depth[set] < 6) return ContextResult::NoMatch;
  int best_record = -1, best_slot = -1, best_confidence = -1;
  const uint16_t sig = context_signature[set];
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!r.valid || r.awaiting_return || r.line == current_line ||
        event_count - r.last_event > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line)) continue;
    for (int j = 0; j < CONTEXTS_PER_RECORD; ++j) {
      if (r.confidence[j] == 0 || event_count - r.context_time[j] > RECORD_LIFETIME) continue;
      const bool exact = r.context[j] == sig && r.confidence[j] >= EXACT_CONFIDENCE;
      const bool prefix = (r.context[j] & 0x00ff) == (sig & 0x00ff) &&
                          r.confidence[j] >= PREFIX_CONFIDENCE;
      if (!exact && !prefix) continue;
      if (r.confidence[j] > best_confidence ||
          (r.confidence[j] == best_confidence &&
           (best_record < 0 || r.context_time[j] > records[set][best_record].context_time[best_slot]))) {
        best_record = i;
        best_slot = j;
        best_confidence = r.confidence[j];
      }
    }
  }
  if (best_record < 0) return ContextResult::NoMatch;
  const int benefit = 2 + best_confidence;
  const int status = issue_candidate(records[set][best_record].line, benefit, true,
                                     best_record, best_slot);
  return status < 0 ? ContextResult::Refused :
         (status == 0 ? ContextResult::NoMatch : ContextResult::Issued);
}

bool update_stride_history(uint64_t line, uint64_t ip, int64_t &stride,
                           uint8_t &confidence) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip) {
    e = IpEntry{ip, line, 0, 0, true};
    stride = 0;
    confidence = 0;
    return false;
  }
  stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  bool predict = false;
  if (stride != 0) {
    if (stride == e.stride) {
      if (e.confidence < 7) ++e.confidence;
      predict = e.confidence >= 2;
    } else {
      e.stride = stride;
      e.confidence = 1;
    }
  }
  e.last_line = line;
  confidence = e.confidence;
  return predict;
}
void issue_stride_candidates(uint64_t line, int64_t stride, uint8_t confidence) {
  if (stride == 0) return;
  const int base_benefit = 2 + confidence;
  for (int d = 1; d <= STRIDE_DEGREE; ++d) {
    const int64_t signed_target = static_cast<int64_t>(line) + stride * d;
    if (signed_target < 0) break;
    const uint64_t target = static_cast<uint64_t>(signed_target);
    if ((target >> 6) != (line >> 6)) break;
    const int benefit = base_benefit - (d - 1) / 2;
    if (issue_candidate(target, benefit, false, -1, -1) < 0) break;
  }
}
}

void pf_init() {
  std::memset(records, 0, sizeof(records));
  std::memset(ways, 0, sizeof(ways));
  std::memset(context_signature, 0, sizeof(context_signature));
  std::memset(context_depth, 0, sizeof(context_depth));
  std::memset(ip_table, 0, sizeof(ip_table));
  std::memset(victims, 0, sizeof(victims));
  std::memset(shadow_price, 0, sizeof(shadow_price));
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

  observe_demand_return(set, line);
  if (cache_hit && way >= 0) {
    ways[set][way].last_use = event_count;
    if (useful_prefetch) {
      const int ri = find_record(set, line);
      if (ri >= 0 && records[set][ri].context_prefetched) {
        Record &r = records[set][ri];
        r.context_useful = true;
        if (r.issued_slot < CONTEXTS_PER_RECORD && r.confidence[r.issued_slot] < 7) {
          ++r.confidence[r.issued_slot];
          r.context_time[r.issued_slot] = event_count;
        }
        r.last_event = event_count;
      }
    }
  } else {
    train_return_context(set, line);
  }

  int64_t stride = 0;
  uint8_t stride_confidence = 0;
  const bool have_stride = update_stride_history(line, ip, stride, stride_confidence);
  const ContextResult result = try_context_prediction(set, line);
  if (result == ContextResult::NoMatch && have_stride)
    issue_stride_candidates(line, stride, stride_confidence);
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