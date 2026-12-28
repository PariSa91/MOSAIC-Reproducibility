#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 16;
constexpr int IP_ENTRIES = 1024;
constexpr int PENDING_ENTRIES = 512;
constexpr uint64_t RECORD_LIFETIME = 65536;
constexpr uint8_t MIN_CONTEXT_CONFIDENCE = 2;

struct Record {
  uint64_t line;
  uint64_t last_event;
  uint16_t context;
  int8_t quality;
  uint8_t confidence;
  bool valid;
  bool awaiting_return;
};

struct WayState {
  uint64_t line;
  uint64_t last_use;
  bool valid;
  bool prefetched;
};

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint64_t last_event;
  bool valid;
};

Record records[NUM_SETS][RECORDS_PER_SET];
WayState ways[NUM_SETS][NUM_WAYS];
uint16_t context_signature[NUM_SETS];
uint8_t context_depth[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
Pending pending[PENDING_ENTRIES];
uint64_t event_count;
uint8_t refusal_pressure;

int set_for_line(uint64_t line) {
  return static_cast<int>(line % NUM_SETS);
}

int find_way(int set, uint64_t line) {
  for (int w = 0; w < NUM_WAYS; ++w)
    if (ways[set][w].valid && ways[set][w].line == line)
      return w;
  return -1;
}

int access_rank(int set, int way) {
  if (way < 0 || way >= NUM_WAYS || !ways[set][way].valid)
    return NUM_WAYS;
  int rank = 0;
  for (int w = 0; w < NUM_WAYS; ++w)
    if (w != way && ways[set][w].valid &&
        ways[set][w].last_use > ways[set][way].last_use)
      ++rank;
  return rank;
}

void update_context(int set, int rank) {
  unsigned code;
  if (rank <= 2) code = 0;
  else if (rank <= 5) code = 1;
  else if (rank <= 9) code = 2;
  else code = 3;
  context_signature[set] = static_cast<uint16_t>(
      ((context_signature[set] << 2) | code) & 0x0fff);
  if (context_depth[set] < 6)
    ++context_depth[set];
}

int find_record(int set, uint64_t line) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (records[set][i].valid && records[set][i].line == line)
      return i;
  return -1;
}

int allocate_record(int set) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (!records[set][i].valid)
      return i;
  int victim = 0;
  for (int i = 1; i < RECORDS_PER_SET; ++i) {
    const Record &a = records[set][i];
    const Record &b = records[set][victim];
    if (a.confidence < b.confidence ||
        (a.confidence == b.confidence && a.last_event < b.last_event))
      victim = i;
  }
  return victim;
}

bool is_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (pending[i].valid &&
        event_count - pending[i].last_event > RECORD_LIFETIME)
      pending[i].valid = false;
    if (pending[i].valid && pending[i].line == line)
      return true;
  }
  return false;
}

void remember_pending(uint64_t line) {
  int slot = -1;
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (!pending[i].valid) {
      slot = i;
      break;
    }
    if (slot < 0 || pending[i].last_event < pending[slot].last_event)
      slot = i;
  }
  pending[slot] = Pending{line, event_count, true};
}

void clear_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line)
      pending[i].valid = false;
}

void adjust_quality(uint64_t line, int delta) {
  const int set = set_for_line(line);
  const int i = find_record(set, line);
  if (i < 0)
    return;
  int q = static_cast<int>(records[set][i].quality) + delta;
  if (q > 7) q = 7;
  if (q < -7) q = -7;
  records[set][i].quality = static_cast<int8_t>(q);
  records[set][i].last_event = event_count;
}

bool issue_prefetch(uint64_t line) {
  const int set = set_for_line(line);
  if (find_way(set, line) >= 0 || is_pending(line))
    return false;
  if (prefetch_line(line << 6, 1) == 0) {
    if (refusal_pressure < 63)
      ++refusal_pressure;
    return false;
  }
  if (refusal_pressure > 0)
    --refusal_pressure;
  remember_pending(line);
  return true;
}

void note_eviction(int set, uint64_t line) {
  int i = find_record(set, line);
  if (i < 0) {
    i = allocate_record(set);
    records[set][i] = Record{};
    records[set][i].valid = true;
    records[set][i].line = line;
  }
  records[set][i].awaiting_return = true;
  records[set][i].last_event = event_count;
}

void train_return(int set, uint64_t line) {
  const int i = find_record(set, line);
  if (i < 0)
    return;
  Record &r = records[set][i];
  if (!r.awaiting_return || event_count - r.last_event > RECORD_LIFETIME)
    return;

  // Confidence reflects repeated agreement on the context, not merely
  // repeated returns of the same line in unrelated contexts.
  if (r.confidence == 0 || r.context != context_signature[set]) {
    r.context = context_signature[set];
    r.confidence = 1;
  } else if (r.confidence < 7) {
    ++r.confidence;
  }
  r.awaiting_return = false;
  r.last_event = event_count;
}

// 0: no eligible context candidate; 1: request accepted; 2: candidate
// existed but was refused (so avoid adding backstop traffic this access).
int try_context_prediction(int set, uint64_t current_line) {
  if (context_depth[set] < 6)
    return 0;
  int best = -1;
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!r.valid || r.awaiting_return ||
        r.confidence < MIN_CONTEXT_CONFIDENCE || r.quality <= -3 ||
        r.context != context_signature[set] || r.line == current_line ||
        event_count - r.last_event > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line))
      continue;
    if (best < 0 || r.confidence > records[set][best].confidence ||
        (r.confidence == records[set][best].confidence &&
         r.quality > records[set][best].quality) ||
        (r.confidence == records[set][best].confidence &&
         r.quality == records[set][best].quality &&
         r.last_event > records[set][best].last_event))
      best = i;
  }
  if (best < 0)
    return 0;
  return issue_prefetch(records[set][best].line) ? 1 : 2;
}

bool try_stride(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip) {
    e = IpEntry{ip, line, 0, true};
    return false;
  }
  const int64_t stride = static_cast<int64_t>(line) -
                         static_cast<int64_t>(e.last_line);
  bool issued = false;
  int degree = 6;
  if (refusal_pressure >= 12) degree = 2;
  else if (refusal_pressure >= 5) degree = 4;
  if (stride != 0 && stride == e.stride) {
    for (int d = 1; d <= degree; ++d) {
      const int64_t target_signed = static_cast<int64_t>(line) + stride * d;
      if (target_signed < 0)
        break;
      const uint64_t target = static_cast<uint64_t>(target_signed);
      if ((target >> 6) != (line >> 6))
        break;
      if (issue_prefetch(target))
        issued = true;
    }
  }
  if (stride != 0)
    e.stride = stride;
  e.last_line = line;
  return issued;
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
  refusal_pressure = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++event_count;
  const uint64_t line = addr >> 6;
  const int set = set_for_line(line);
  const int way = find_way(set, line);
  const int rank = (cache_hit && way >= 0) ? access_rank(set, way) : NUM_WAYS;

  if (useful_prefetch && way >= 0) {
    adjust_quality(line, 1);
    ways[set][way].prefetched = false;
  }

  update_context(set, rank);
  train_return(set, line);
  if (cache_hit && way >= 0)
    ways[set][way].last_use = event_count;

  const int context_result = try_context_prediction(set, line);
  if (context_result == 0)
    try_stride(line, ip);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS)
    return;
  ++event_count;
  const uint64_t line = addr >> 6;
  clear_pending(line);

  if (ways[set][way].valid && ways[set][way].prefetched)
    adjust_quality(ways[set][way].line, -1);
  if (evicted_addr != 0)
    note_eviction(set, evicted_addr >> 6);

  ways[set][way].line = line;
  ways[set][way].valid = true;
  ways[set][way].prefetched = (prefetch != 0);
  ways[set][way].last_use = event_count;
}