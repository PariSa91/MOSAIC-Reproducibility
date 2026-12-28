#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 16;
constexpr int IP_ENTRIES = 1024;
constexpr int PENDING_ENTRIES = 512;
constexpr uint64_t RECORD_LIFETIME = 65536;
constexpr int STRIDE_DEGREE = 6;
constexpr uint32_t CONTEXT_MASK = (1u << 18) - 1;
constexpr uint32_t SUFFIX4_MASK = (1u << 12) - 1;
constexpr uint32_t SUFFIX3_MASK = (1u << 9) - 1;

struct Record {
  uint64_t line;
  uint64_t last_event;
  uint32_t context;
  uint8_t confidence;
  uint8_t early_trust;
  uint8_t issued_depth;
  bool valid;
  bool awaiting_return;
  bool context_request_issued;
  bool context_prefetched;
  bool context_useful;
};

struct WayState {
  uint64_t line;
  uint64_t last_use;
  bool valid;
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
uint32_t context_signature[NUM_SETS];
uint8_t context_depth[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
Pending pending[PENDING_ENTRIES];
uint64_t event_count;

int set_for_line(uint64_t line) {
  return static_cast<int>(line % NUM_SETS);
}

int find_way(int set, uint64_t line) {
  for (int w = 0; w < NUM_WAYS; ++w)
    if (ways[set][w].valid && ways[set][w].line == line)
      return w;
  return -1;
}

int find_record(int set, uint64_t line) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (records[set][i].valid && records[set][i].line == line)
      return i;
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

uint32_t rank_code(int rank) {
  if (rank <= 1) return 0;
  if (rank <= 3) return 1;
  if (rank <= 5) return 2;
  if (rank <= 7) return 3;
  if (rank <= 9) return 4;
  if (rank < NUM_WAYS) return 5;
  return 6;
}

void update_context(int set, int rank) {
  context_signature[set] =
      ((context_signature[set] << 3) | rank_code(rank)) & CONTEXT_MASK;
  if (context_depth[set] < 6)
    ++context_depth[set];
}

int allocate_record(int set) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (!records[set][i].valid)
      return i;
  int victim = 0;
  for (int i = 1; i < RECORDS_PER_SET; ++i)
    if (records[set][i].last_event < records[set][victim].last_event)
      victim = i;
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
  pending[slot].line = line;
  pending[slot].last_event = event_count;
  pending[slot].valid = true;
}

void clear_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line)
      pending[i].valid = false;
}

// Returns 1 for an accepted request, 0 for a duplicate/resident line,
// and -1 when the hardware refuses the request.
int issue_prefetch(uint64_t line) {
  const int set = set_for_line(line);
  if (find_way(set, line) >= 0 || is_pending(line))
    return 0;
  if (prefetch_line(line << 6, 1) == 0)
    return -1;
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
    if (r.confidence > 0) --r.confidence;
    if (r.early_trust > 0) --r.early_trust;
  }
  r.context_prefetched = false;
  r.context_useful = false;
  r.context_request_issued = false;
  r.issued_depth = 0;
  r.awaiting_return = true;
  r.last_event = event_count;
}

void train_return(int set, uint64_t line) {
  const int i = find_record(set, line);
  if (i < 0)
    return;
  Record &r = records[set][i];
  if (!r.awaiting_return || event_count - r.last_event > RECORD_LIFETIME)
    return;

  if (r.confidence == 0) {
    r.confidence = 1;
  } else if (r.context == context_signature[set]) {
    if (r.confidence < 7) ++r.confidence;
  } else {
    r.confidence = (r.confidence > 1)
                       ? static_cast<uint8_t>(r.confidence - 2)
                       : 0;
  }
  r.context = context_signature[set];
  r.awaiting_return = false;
  r.last_event = event_count;
}

bool better_record(int candidate, int current, int set) {
  if (current < 0) return true;
  const Record &a = records[set][candidate];
  const Record &b = records[set][current];
  return a.confidence > b.confidence ||
         (a.confidence == b.confidence && a.last_event > b.last_event);
}

bool try_context_prediction(int set, uint64_t current_line) {
  if (context_depth[set] < 6)
    return false;

  int exact = -1;
  int suffix4 = -1;
  int suffix3 = -1;
  const uint32_t sig = context_signature[set];
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!r.valid || r.awaiting_return || r.line == current_line ||
        event_count - r.last_event > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line))
      continue;

    if (r.confidence >= 2 && r.context == sig) {
      if (better_record(i, exact, set)) exact = i;
    } else if (r.confidence >= 4 &&
               (r.context & SUFFIX4_MASK) == (sig & SUFFIX4_MASK)) {
      if (better_record(i, suffix4, set)) suffix4 = i;
    } else if (r.confidence >= 6 && r.early_trust >= 2 &&
               (r.context & SUFFIX3_MASK) == (sig & SUFFIX3_MASK)) {
      if (better_record(i, suffix3, set)) suffix3 = i;
    }
  }

  int selected = exact;
  uint8_t depth = 6;
  if (selected < 0 && suffix4 >= 0) {
    selected = suffix4;
    depth = 4;
  }
  if (selected < 0 && suffix3 >= 0) {
    selected = suffix3;
    depth = 3;
  }
  if (selected < 0)
    return false;

  const uint64_t target = records[set][selected].line;
  const int result = issue_prefetch(target);
  if (result != 1)
    return false;
  records[set][selected].context_request_issued = true;
  records[set][selected].issued_depth = depth;
  return true;
}

bool update_stride(uint64_t line, uint64_t ip, bool allow_issue) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip) {
    e = IpEntry{ip, line, 0, true};
    return false;
  }

  const int64_t stride = static_cast<int64_t>(line) -
                         static_cast<int64_t>(e.last_line);
  bool issued = false;
  if (allow_issue && stride != 0 && stride == e.stride) {
    for (int d = 1; d <= STRIDE_DEGREE; ++d) {
      const int64_t target_signed = static_cast<int64_t>(line) + stride * d;
      if (target_signed < 0)
        break;
      const uint64_t target = static_cast<uint64_t>(target_signed);
      if ((target >> 6) != (line >> 6))
        break;
      const int result = issue_prefetch(target);
      if (result == 1)
        issued = true;
      else if (result < 0)
        break;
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
        if (r.issued_depth <= 4 && r.early_trust < 3) ++r.early_trust;
        r.last_event = event_count;
      }
    }
  } else {
    train_return(set, line);
  }

  const bool context_issued = try_context_prediction(set, line);
  update_stride(line, ip, !context_issued);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)prefetch;
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS)
    return;
  ++event_count;
  const uint64_t line = addr >> 6;
  clear_pending(line);

  if (evicted_addr != 0)
    note_eviction(set, evicted_addr >> 6);

  const int ri = find_record(set, line);
  if (ri >= 0 && records[set][ri].context_request_issued) {
    records[set][ri].context_request_issued = false;
    records[set][ri].context_prefetched = true;
    records[set][ri].context_useful = false;
  }

  ways[set][way].line = line;
  ways[set][way].valid = true;
  ways[set][way].last_use = event_count;
}