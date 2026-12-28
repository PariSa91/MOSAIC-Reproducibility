#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 16;
constexpr int PENDING_ENTRIES = 256;
constexpr uint32_t RECORD_LIFETIME = 65536;
constexpr uint8_t EXACT_CONFIDENCE = 2;
constexpr uint8_t PREFIX_CONFIDENCE = 4;

enum RecordFlags : uint8_t {
  REC_VALID = 1u << 0,
  REC_AWAITING_RETURN = 1u << 1,
  REC_REQUEST_ISSUED = 1u << 2,
  REC_PREFETCHED = 1u << 3,
  REC_USEFUL = 1u << 4
};

struct Record {
  uint64_t line;
  uint32_t last_event;
  uint16_t context;
  uint8_t confidence;
  uint8_t flags;
};

struct Pending {
  uint64_t line;
  uint32_t last_event;
  uint8_t valid;
};

static_assert(sizeof(Record) <= 16, "record metadata budget");
static_assert(sizeof(Pending) <= 16, "pending metadata budget");

Record records[NUM_SETS][RECORDS_PER_SET];
uint64_t way_lines[NUM_SETS][NUM_WAYS];
uint8_t way_rank[NUM_SETS][NUM_WAYS];
uint16_t valid_ways[NUM_SETS];
uint16_t context_signature[NUM_SETS];
uint8_t context_depth[NUM_SETS];
uint8_t pressure[NUM_SETS];
int8_t outcome_score[NUM_SETS];
bool pressure_blocked[NUM_SETS];
Pending pending[PENDING_ENTRIES];
uint32_t event_count;

inline bool has_flag(const Record &r, uint8_t flag) {
  return (r.flags & flag) != 0;
}

inline int set_for_line(uint64_t line) {
  return static_cast<int>(line & (NUM_SETS - 1));
}

int find_way(int set, uint64_t line) {
  const uint16_t mask = valid_ways[set];
  for (int w = 0; w < NUM_WAYS; ++w)
    if ((mask & (1u << w)) && way_lines[set][w] == line)
      return w;
  return -1;
}

int find_record(int set, uint64_t line) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (has_flag(records[set][i], REC_VALID) && records[set][i].line == line)
      return i;
  return -1;
}

void touch_way(int set, int way) {
  const uint8_t old_rank = way_rank[set][way];
  for (int w = 0; w < NUM_WAYS; ++w) {
    if (w != way && (valid_ways[set] & (1u << w)) &&
        way_rank[set][w] < old_rank)
      ++way_rank[set][w];
  }
  way_rank[set][way] = 0;
}

int allocate_record(int set) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (!has_flag(records[set][i], REC_VALID))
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
        static_cast<uint32_t>(event_count - pending[i].last_event) > RECORD_LIFETIME)
      pending[i].valid = 0;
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
  pending[slot].valid = 1;
}

void clear_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line)
      pending[i].valid = 0;
}

void update_admission_state(int set) {
  const int high_threshold = 8 + static_cast<int>(outcome_score[set]);
  const int low_threshold = high_threshold - 3;
  if (pressure_blocked[set]) {
    if (pressure[set] <= low_threshold)
      pressure_blocked[set] = false;
  } else if (pressure[set] >= high_threshold) {
    pressure_blocked[set] = true;
  }
}

void add_pressure(int set, int amount) {
  const int value = static_cast<int>(pressure[set]) + amount;
  pressure[set] = static_cast<uint8_t>(value > 15 ? 15 : value);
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

void note_eviction(int set, uint64_t line) {
  int i = find_record(set, line);
  if (i < 0) {
    i = allocate_record(set);
    records[set][i] = Record{};
    records[set][i].line = line;
    records[set][i].flags = REC_VALID;
  }
  Record &r = records[set][i];
  if (has_flag(r, REC_PREFETCHED) && !has_flag(r, REC_USEFUL)) {
    if (r.confidence > 0)
      --r.confidence;
    if (outcome_score[set] > -4)
      --outcome_score[set];
  }
  r.flags &= static_cast<uint8_t>(~(REC_PREFETCHED | REC_USEFUL | REC_REQUEST_ISSUED));
  r.flags |= REC_AWAITING_RETURN;
  r.last_event = event_count;
}

void train_return(int set, uint64_t line) {
  const int i = find_record(set, line);
  if (i < 0)
    return;
  Record &r = records[set][i];
  if (!has_flag(r, REC_AWAITING_RETURN) ||
      static_cast<uint32_t>(event_count - r.last_event) > RECORD_LIFETIME)
    return;

  if (r.confidence == 0) {
    r.confidence = 1;
  } else if (r.context == context_signature[set]) {
    if (r.confidence < 7)
      ++r.confidence;
  } else {
    r.confidence = (r.confidence > 1)
                       ? static_cast<uint8_t>(r.confidence - 2)
                       : 0;
  }
  r.context = context_signature[set];
  r.flags &= static_cast<uint8_t>(~REC_AWAITING_RETURN);
  r.last_event = event_count;
}

bool issue_context_prefetch(uint64_t line, int record_index, int set) {
  if (pressure_blocked[set] || find_way(set, line) >= 0 || is_pending(line))
    return false;
  if (prefetch_line(line << 6, 1) == 0)
    return false;
  remember_pending(line);
  records[set][record_index].flags |= REC_REQUEST_ISSUED;
  return true;
}

void try_context_prediction(int set, uint64_t current_line) {
  if (context_depth[set] < 6)
    return;

  int exact = -1;
  int prefix = -1;
  const uint16_t sig = context_signature[set];
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!has_flag(r, REC_VALID) || has_flag(r, REC_AWAITING_RETURN) ||
        r.line == current_line ||
        static_cast<uint32_t>(event_count - r.last_event) > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line))
      continue;

    if (r.confidence >= EXACT_CONFIDENCE && r.context == sig) {
      if (exact < 0 || r.confidence > records[set][exact].confidence ||
          (r.confidence == records[set][exact].confidence &&
           r.last_event > records[set][exact].last_event))
        exact = i;
    } else if (r.confidence >= PREFIX_CONFIDENCE &&
               (r.context & 0x00ff) == (sig & 0x00ff)) {
      if (prefix < 0 || r.confidence > records[set][prefix].confidence ||
          (r.confidence == records[set][prefix].confidence &&
           r.last_event > records[set][prefix].last_event))
        prefix = i;
    }
  }

  if (exact >= 0)
    issue_context_prefetch(records[set][exact].line, exact, set);
  else if (prefix >= 0)
    issue_context_prefetch(records[set][prefix].line, prefix, set);
}
}

void pf_init() {
  std::memset(records, 0, sizeof(records));
  std::memset(way_lines, 0, sizeof(way_lines));
  std::memset(way_rank, 0, sizeof(way_rank));
  std::memset(valid_ways, 0, sizeof(valid_ways));
  std::memset(context_signature, 0, sizeof(context_signature));
  std::memset(context_depth, 0, sizeof(context_depth));
  std::memset(pressure, 0, sizeof(pressure));
  std::memset(outcome_score, 0, sizeof(outcome_score));
  std::memset(pressure_blocked, 0, sizeof(pressure_blocked));
  std::memset(pending, 0, sizeof(pending));
  event_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++event_count;
  const uint64_t line = addr >> 6;
  const int set = set_for_line(line);

  if (pressure[set] > 0)
    --pressure[set];

  const int way = find_way(set, line);
  const int rank = (cache_hit && way >= 0) ? way_rank[set][way] : NUM_WAYS;
  update_context(set, rank);

  if (cache_hit && way >= 0) {
    touch_way(set, way);
    if (useful_prefetch) {
      const int ri = find_record(set, line);
      if (ri >= 0 && has_flag(records[set][ri], REC_PREFETCHED)) {
        Record &r = records[set][ri];
        r.flags |= REC_USEFUL;
        if (r.confidence < 7)
          ++r.confidence;
        r.last_event = event_count;
        if (outcome_score[set] < 4)
          ++outcome_score[set];
      }
    }
  } else {
    train_return(set, line);
  }

  update_admission_state(set);
  try_context_prediction(set, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS)
    return;
  ++event_count;
  const uint64_t line = addr >> 6;
  clear_pending(line);

  if (evicted_addr != 0)
    note_eviction(set, evicted_addr >> 6);

  const int ri = find_record(set, line);
  if (ri >= 0 && has_flag(records[set][ri], REC_REQUEST_ISSUED)) {
    records[set][ri].flags &= static_cast<uint8_t>(~REC_REQUEST_ISSUED);
    records[set][ri].flags |= REC_PREFETCHED;
    records[set][ri].flags &= static_cast<uint8_t>(~REC_USEFUL);
  }

  // Remove the displaced way, compact the remaining LRU ranks, then insert MRU.
  valid_ways[set] &= static_cast<uint16_t>(~(1u << way));
  uint8_t compacted[NUM_WAYS];
  for (int w = 0; w < NUM_WAYS; ++w) {
    if (!(valid_ways[set] & (1u << w)))
      continue;
    uint8_t rank = 0;
    for (int other = 0; other < NUM_WAYS; ++other)
      if ((valid_ways[set] & (1u << other)) &&
          way_rank[set][other] < way_rank[set][w])
        ++rank;
    compacted[w] = rank;
  }
  for (int w = 0; w < NUM_WAYS; ++w) {
    if (valid_ways[set] & (1u << w))
      way_rank[set][w] = static_cast<uint8_t>(compacted[w] + 1);
  }
  way_lines[set][way] = line;
  way_rank[set][way] = 0;
  valid_ways[set] |= static_cast<uint16_t>(1u << way);

  add_pressure(set, prefetch ? 1 : 2);
  if (evicted_addr != 0)
    add_pressure(set, 2);
  update_admission_state(set);
}