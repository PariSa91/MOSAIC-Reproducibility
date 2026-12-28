#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 16;
constexpr int IP_ENTRIES = 1024;
constexpr int PENDING_ENTRIES = 512;
constexpr uint64_t RECORD_LIFETIME = 65536;
constexpr uint8_t PREFETCH_CONFIDENCE = 2;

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

struct WayState {
  uint64_t line;
  uint64_t last_use;
  uint64_t source_ip;
  bool valid;
  bool was_prefetched;
  bool stride_source;
};

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t stable;
  uint8_t quality;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint64_t last_event;
  uint64_t source_ip;
  bool valid;
  bool stride_source;
};

Record records[NUM_SETS][RECORDS_PER_SET];
WayState ways[NUM_SETS][NUM_WAYS];
uint16_t context_signature[NUM_SETS];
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

int find_ip(uint64_t ip) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  return e.valid && e.tag == ip ? static_cast<int>(ip % IP_ENTRIES) : -1;
}

void adjust_ip_quality(uint64_t ip, int delta) {
  const int index = find_ip(ip);
  if (index < 0)
    return;
  IpEntry &e = ip_table[index];
  int q = static_cast<int>(e.quality) + delta;
  if (q < 0) q = 0;
  if (q > 8) q = 8;
  e.quality = static_cast<uint8_t>(q);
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

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i) {
    if (pending[i].valid && event_count - pending[i].last_event > RECORD_LIFETIME)
      pending[i].valid = false;
    if (pending[i].valid && pending[i].line == line)
      return i;
  }
  return -1;
}

bool is_pending(uint64_t line) {
  return find_pending(line) >= 0;
}

void remember_pending(uint64_t line, bool stride_source, uint64_t source_ip) {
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
  pending[slot].source_ip = source_ip;
  pending[slot].stride_source = stride_source;
  pending[slot].valid = true;
}

bool issue_prefetch(uint64_t line, bool stride_source, uint64_t source_ip) {
  const int set = set_for_line(line);
  if (find_way(set, line) >= 0 || is_pending(line))
    return false;
  if (prefetch_line(line << 6, 1) == 0)
    return false;
  remember_pending(line, stride_source, source_ip);
  return true;
}

bool issue_context_prefetch(uint64_t line, int record_index, int set) {
  if (find_way(set, line) >= 0 || is_pending(line))
    return false;
  if (prefetch_line(line << 6, 1) == 0)
    return false;
  remember_pending(line, false, 0);
  records[set][record_index].context_request_issued = true;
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
  Record &r = records[set][i];
  if (r.context_prefetched && !r.context_useful && r.confidence > 0)
    --r.confidence;
  r.context_prefetched = false;
  r.context_useful = false;
  r.context_request_issued = false;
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
    if (r.confidence < 7)
      ++r.confidence;
  } else if (r.confidence > 0) {
    --r.confidence;
  }
  r.context = context_signature[set];
  r.awaiting_return = false;
  r.last_event = event_count;
}

bool try_context_prediction(int set, uint64_t current_line) {
  if (context_depth[set] < 6)
    return false;
  int best = -1;
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!r.valid || r.awaiting_return || r.confidence < PREFETCH_CONFIDENCE ||
        r.context != context_signature[set] || r.line == current_line ||
        event_count - r.last_event > RECORD_LIFETIME ||
        find_way(set, r.line) >= 0 || is_pending(r.line))
      continue;
    if (best < 0 || r.confidence > records[set][best].confidence ||
        (r.confidence == records[set][best].confidence &&
         r.last_event > records[set][best].last_event))
      best = i;
  }
  return best >= 0 &&
         issue_context_prefetch(records[set][best].line, best, set);
}

bool try_stride(uint64_t line, uint64_t ip) {
  IpEntry &e = ip_table[ip % IP_ENTRIES];
  if (!e.valid || e.tag != ip) {
    e = IpEntry{};
    e.tag = ip;
    e.last_line = line;
    e.quality = 2;
    e.valid = true;
    return false;
  }

  const int64_t stride = static_cast<int64_t>(line) -
                         static_cast<int64_t>(e.last_line);
  bool issued = false;
  if (stride != 0 && stride == e.stride) {
    if (e.stable < 7)
      ++e.stable;
    // Require a repeat beyond initial stride detection. Low-outcome PCs use
    // a short degree; useful history earns a larger, but bounded, lead.
    if (e.stable >= 2) {
      const int degree = 2 + static_cast<int>(e.quality) / 2;
      for (int d = 1; d <= degree; ++d) {
        const int64_t target_signed = static_cast<int64_t>(line) + stride * d;
        if (target_signed < 0)
          break;
        const uint64_t target = static_cast<uint64_t>(target_signed);
        if ((target >> 6) != (line >> 6))
          break;
        if (issue_prefetch(target, true, ip))
          issued = true;
      }
    }
  } else if (stride != 0) {
    e.stride = stride;
    e.stable = 0;
  }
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
        if (r.confidence < 7)
          ++r.confidence;
        r.last_event = event_count;
      }
      if (ways[set][way].was_prefetched && ways[set][way].stride_source)
        adjust_ip_quality(ways[set][way].source_ip, 1);
      ways[set][way].was_prefetched = false;
      ways[set][way].stride_source = false;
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

  if (ways[set][way].valid && ways[set][way].was_prefetched) {
    if (ways[set][way].stride_source)
      adjust_ip_quality(ways[set][way].source_ip, -1);
  }
  if (evicted_addr != 0)
    note_eviction(set, evicted_addr >> 6);

  uint64_t source_ip = 0;
  bool stride_source = false;
  const int pi = find_pending(line);
  if (pi >= 0) {
    source_ip = pending[pi].source_ip;
    stride_source = pending[pi].stride_source;
    pending[pi].valid = false;
  }

  const int ri = find_record(set, line);
  if (ri >= 0 && records[set][ri].context_request_issued) {
    records[set][ri].context_request_issued = false;
    records[set][ri].context_prefetched = true;
    records[set][ri].context_useful = false;
  }

  ways[set][way].line = line;
  ways[set][way].valid = true;
  ways[set][way].last_use = event_count;
  ways[set][way].was_prefetched = (prefetch != 0);
  ways[set][way].stride_source = (prefetch != 0) && stride_source;
  ways[set][way].source_ip = source_ip;
}