#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 8;
constexpr int IP_ENTRIES = 128;
constexpr int TRACK_ENTRIES = 256;
constexpr uint32_t RECORD_LIFETIME = 65536;

// Record flags.
constexpr uint8_t RF_VALID = 1;
constexpr uint8_t RF_AWAITING = 2;
constexpr uint8_t RF_REQUESTED = 4;
constexpr uint8_t RF_PREFETCHED = 8;
constexpr uint8_t RF_USEFUL = 16;

// Tracked prefetch flags.
constexpr uint8_t TF_VALID = 1;
constexpr uint8_t TF_PENDING = 2;
constexpr uint8_t TF_RESIDENT = 4;
constexpr uint8_t TF_USED = 8;
constexpr uint8_t TF_STRIDE = 16;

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
  uint8_t degree;
  uint8_t valid;
  uint16_t generation;
};

struct Track {
  uint64_t line;
  uint32_t last_event;
  uint16_t generation;
  uint8_t ip_index;
  uint8_t flags;
};

Record records[NUM_SETS][RECORDS_PER_SET];
uint64_t way_line[NUM_SETS][NUM_WAYS];
uint64_t way_valid[NUM_SETS];
uint8_t way_rank[NUM_SETS][NUM_WAYS];
uint16_t context_signature[NUM_SETS];
uint8_t context_depth[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
Track tracked[TRACK_ENTRIES];
uint32_t event_count;

int set_for_line(uint64_t line) {
  return static_cast<int>(line % NUM_SETS);
}

int find_way(int set, uint64_t line) {
  const uint64_t mask = way_valid[set];
  for (int w = 0; w < NUM_WAYS; ++w)
    if ((mask & (uint64_t(1) << w)) && way_line[set][w] == line)
      return w;
  return -1;
}

int find_record(int set, uint64_t line) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if ((records[set][i].flags & RF_VALID) && records[set][i].line == line)
      return i;
  return -1;
}

int find_track(uint64_t line) {
  for (int i = 0; i < TRACK_ENTRIES; ++i)
    if ((tracked[i].flags & TF_VALID) && tracked[i].line == line)
      return i;
  return -1;
}

void erase_track(uint64_t line) {
  const int i = find_track(line);
  if (i >= 0)
    tracked[i].flags = 0;
}

void remember_track(uint64_t line, bool stride, int ip_index) {
  int slot = find_track(line);
  if (slot < 0) {
    slot = -1;
    for (int i = 0; i < TRACK_ENTRIES; ++i) {
      if (!(tracked[i].flags & TF_VALID)) {
        slot = i;
        break;
      }
      if (slot < 0 || static_cast<uint32_t>(event_count - tracked[i].last_event) >
                          static_cast<uint32_t>(event_count - tracked[slot].last_event))
        slot = i;
    }
  }
  Track &t = tracked[slot];
  t.line = line;
  t.last_event = event_count;
  t.ip_index = static_cast<uint8_t>(ip_index);
  t.generation = (stride && ip_index >= 0) ? ip_table[ip_index].generation : 0;
  t.flags = TF_VALID | TF_PENDING | (stride ? TF_STRIDE : 0);
}

int allocate_record(int set) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (!(records[set][i].flags & RF_VALID))
      return i;
  int victim = 0;
  for (int i = 1; i < RECORDS_PER_SET; ++i)
    if (static_cast<uint32_t>(event_count - records[set][i].last_event) >
        static_cast<uint32_t>(event_count - records[set][victim].last_event))
      victim = i;
  return victim;
}

void update_context(int set, int rank) {
  unsigned code = (rank <= 2) ? 0 : (rank <= 5) ? 1 : (rank <= 9) ? 2 : 3;
  context_signature[set] = static_cast<uint16_t>(
      ((context_signature[set] << 2) | code) & 0x0fff);
  if (context_depth[set] < 6)
    ++context_depth[set];
}

void update_lru_hit(int set, int way) {
  const uint8_t old_rank = way_rank[set][way];
  for (int w = 0; w < NUM_WAYS; ++w)
    if (w != way && (way_valid[set] & (uint64_t(1) << w)) &&
        way_rank[set][w] < old_rank)
      ++way_rank[set][w];
  way_rank[set][way] = 0;
}

void train_return(int set, uint64_t line) {
  const int i = find_record(set, line);
  if (i < 0)
    return;
  Record &r = records[set][i];
  if (!(r.flags & RF_AWAITING) ||
      static_cast<uint32_t>(event_count - r.last_event) > RECORD_LIFETIME)
    return;

  if (r.confidence == 0) {
    r.confidence = 1;
  } else if (r.context == context_signature[set]) {
    if (r.confidence < 7)
      ++r.confidence;
  } else {
    r.confidence = (r.confidence > 1) ? static_cast<uint8_t>(r.confidence - 2) : 0;
  }
  r.context = context_signature[set];
  r.flags &= static_cast<uint8_t>(~RF_AWAITING);
  r.last_event = event_count;
}

void note_eviction(int set, uint64_t line) {
  int i = find_record(set, line);
  if (i < 0) {
    i = allocate_record(set);
    records[set][i] = Record{};
    records[set][i].line = line;
    records[set][i].flags = RF_VALID;
  }
  Record &r = records[set][i];
  if ((r.flags & RF_PREFETCHED) && !(r.flags & RF_USEFUL) && r.confidence > 0)
    --r.confidence;
  r.flags &= static_cast<uint8_t>(~(RF_PREFETCHED | RF_USEFUL | RF_REQUESTED));
  r.flags |= RF_AWAITING;
  r.last_event = event_count;
}

void adjust_stride_degree(const Track &t, bool useful) {
  if (!(t.flags & TF_STRIDE) || t.ip_index >= IP_ENTRIES)
    return;
  IpEntry &e = ip_table[t.ip_index];
  if (!e.valid || e.generation != t.generation)
    return;
  if (useful) {
    if (e.degree < 6)
      ++e.degree;
  } else if (e.degree > 1) {
    --e.degree;
  }
}

bool issue_prefetch(uint64_t line, bool stride, int ip_index) {
  const int set = set_for_line(line);
  if (find_way(set, line) >= 0)
    return false;
  const int ti = find_track(line);
  if (ti >= 0 && (tracked[ti].flags & TF_PENDING))
    return false;
  if (prefetch_line(line << 6, 1) == 0) {
    if (stride && ip_index >= 0 && ip_table[ip_index].degree > 1)
      --ip_table[ip_index].degree;
    return false;
  }
  remember_track(line, stride, ip_index);
  return true;
}

// Returns true if the context model selected a candidate, even if the request
// was refused. This prevents a refused context prediction from triggering a
// second burst of fallback requests on the same load.
bool try_context_prediction(int set, uint64_t current_line) {
  if (context_depth[set] < 6)
    return false;

  int exact = -1;
  int suffix4 = -1;
  int suffix3 = -1;
  const uint16_t sig = context_signature[set];
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!(r.flags & RF_VALID) || (r.flags & RF_AWAITING) ||
        r.line == current_line ||
        static_cast<uint32_t>(event_count - r.last_event) > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0)
      continue;
    const int ti = find_track(r.line);
    if (ti >= 0 && (tracked[ti].flags & TF_PENDING))
      continue;

    if (r.confidence >= 2 && r.context == sig) {
      if (exact < 0 || r.confidence > records[set][exact].confidence ||
          (r.confidence == records[set][exact].confidence &&
           static_cast<uint32_t>(event_count - r.last_event) <
               static_cast<uint32_t>(event_count - records[set][exact].last_event)))
        exact = i;
    } else if (r.confidence >= 4 && (r.context & 0x00ff) == (sig & 0x00ff)) {
      if (suffix4 < 0 || r.confidence > records[set][suffix4].confidence)
        suffix4 = i;
    } else if (r.confidence >= 6 && (r.context & 0x003f) == (sig & 0x003f)) {
      if (suffix3 < 0 || r.confidence > records[set][suffix3].confidence)
        suffix3 = i;
    }
  }

  int chosen = exact;
  if (chosen < 0) chosen = suffix3;
  if (chosen < 0) chosen = suffix4;
  if (chosen < 0)
    return false;

  const uint64_t target = records[set][chosen].line;
  const bool accepted = issue_prefetch(target, false, -1);
  if (accepted)
    records[set][chosen].flags |= RF_REQUESTED;
  return true;
}

int get_ip_entry(uint64_t ip) {
  const int index = static_cast<int>(ip % IP_ENTRIES);
  IpEntry &e = ip_table[index];
  if (!e.valid || e.tag != ip) {
    const uint16_t next_generation = static_cast<uint16_t>(e.generation + 1);
    e = IpEntry{};
    e.tag = ip;
    e.last_line = 0;
    e.stride = 0;
    e.degree = 4;
    e.valid = 1;
    e.generation = next_generation;
  }
  return index;
}

void try_stride(uint64_t line, uint64_t ip) {
  const int index = get_ip_entry(ip);
  IpEntry &e = ip_table[index];
  if (e.last_line == 0) {
    e.last_line = line;
    return;
  }

  int32_t stride = 0;
  if (line > e.last_line && line - e.last_line <= 0x7fffffffULL)
    stride = static_cast<int32_t>(line - e.last_line);
  else if (line < e.last_line && e.last_line - line <= 0x80000000ULL)
    stride = -static_cast<int32_t>(e.last_line - line);

  if (stride != 0 && stride == e.stride) {
    for (int d = 1; d <= e.degree; ++d) {
      const int64_t target_signed = static_cast<int64_t>(line) +
                                    static_cast<int64_t>(stride) * d;
      if (target_signed < 0)
        break;
      const uint64_t target = static_cast<uint64_t>(target_signed);
      if ((target >> 6) != (line >> 6))
        break;
      if (!issue_prefetch(target, true, index))
        break;
    }
  }
  if (stride != 0)
    e.stride = stride;
  e.last_line = line;
}
}

void pf_init() {
  std::memset(records, 0, sizeof(records));
  std::memset(way_line, 0, sizeof(way_line));
  std::memset(way_valid, 0, sizeof(way_valid));
  std::memset(way_rank, 0, sizeof(way_rank));
  std::memset(context_signature, 0, sizeof(context_signature));
  std::memset(context_depth, 0, sizeof(context_depth));
  std::memset(ip_table, 0, sizeof(ip_table));
  std::memset(tracked, 0, sizeof(tracked));
  event_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++event_count;
  const uint64_t line = addr >> 6;
  const int set = set_for_line(line);
  const int way = find_way(set, line);
  const int rank = (cache_hit && way >= 0) ? way_rank[set][way] : NUM_WAYS;

  update_context(set, rank);
  if (cache_hit && way >= 0) {
    update_lru_hit(set, way);
    if (useful_prefetch) {
      const int ti = find_track(line);
      if (ti >= 0) {
        Track &t = tracked[ti];
        t.flags |= TF_USED;
        adjust_stride_degree(t, true);
      }
      const int ri = find_record(set, line);
      if (ri >= 0 && (records[set][ri].flags & RF_PREFETCHED)) {
        Record &r = records[set][ri];
        r.flags |= RF_USEFUL;
        if (r.confidence < 7)
          ++r.confidence;
        r.last_event = event_count;
      }
    }
  } else {
    train_return(set, line);
  }

  if (!try_context_prediction(set, line))
    try_stride(line, ip);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS)
    return;
  ++event_count;
  const uint64_t line = addr >> 6;
  const uint64_t bit = uint64_t(1) << way;

  if (way_valid[set] & bit) {
    const uint64_t old_line = way_line[set][way];
    if (old_line != line)
      note_eviction(set, old_line);
  } else if (evicted_addr != 0) {
    note_eviction(set, evicted_addr >> 6);
  }

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int ti = find_track(old_line);
    if (ti >= 0) {
      Track old = tracked[ti];
      if ((old.flags & TF_RESIDENT) && !(old.flags & TF_USED))
        adjust_stride_degree(old, false);
      tracked[ti].flags = 0;
    }
  }

  const int ti = find_track(line);
  if (prefetch) {
    if (ti >= 0) {
      tracked[ti].flags &= static_cast<uint8_t>(~TF_PENDING);
      tracked[ti].flags |= TF_RESIDENT;
      tracked[ti].last_event = event_count;
    }
  } else {
    erase_track(line);
  }

  const int ri = find_record(set, line);
  if (prefetch && ri >= 0 && (records[set][ri].flags & RF_REQUESTED)) {
    records[set][ri].flags &= static_cast<uint8_t>(~RF_REQUESTED);
    records[set][ri].flags |= RF_PREFETCHED;
    records[set][ri].flags &= static_cast<uint8_t>(~RF_USEFUL);
  }

  // A fill makes this way MRU in the tracked LRU state.
  for (int w = 0; w < NUM_WAYS; ++w) {
    if (w != way && (way_valid[set] & (uint64_t(1) << w)) &&
        way_rank[set][w] < NUM_WAYS - 1)
      ++way_rank[set][w];
  }
  way_line[set][way] = line;
  way_valid[set] |= bit;
  way_rank[set][way] = 0;
}