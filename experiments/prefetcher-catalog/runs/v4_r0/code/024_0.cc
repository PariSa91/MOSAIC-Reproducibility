#include "pf_api.h"

#define MIN_LEAD_LOADS 6

namespace {
constexpr int PC_CLASS_BITS = 10;
constexpr int PC_CLASS_COUNT = 1 << PC_CLASS_BITS;
constexpr int PAIR_COUNT = 512;
constexpr int CANDIDATES = 8;
constexpr int HISTORY_LENGTH = 16;
constexpr int EVENT_COUNT = 32;
constexpr int EVENT_LINES = 16;
constexpr int CAPTURE_LOADS = 24;
constexpr int REQUEST_BUCKETS = 256;
constexpr int REQUEST_WAYS = 4;
constexpr int SETS = 64;
constexpr int WAYS = 12;

struct Candidate {
  uint64_t line;
  uint32_t last_issue;
  uint16_t lead;
  uint8_t support;
  uint8_t issued;
  uint8_t useful;
  uint8_t bad;
  uint8_t valid;
};
struct PairEntry {
  uint32_t tag;
  uint8_t valid;
  Candidate candidate[CANDIDATES];
};
struct EventLine {
  uint64_t line;
  uint16_t lead;
};
struct TrainEvent {
  uint32_t tag;
  uint32_t start;
  uint8_t pair_index;
  uint8_t count;
  uint8_t active;
  EventLine lines[EVENT_LINES];
};
struct HistoryEntry {
  uint16_t pc_class;
  uint8_t valid;
};
struct Request {
  uint64_t line;
  uint32_t age;
  uint32_t pair_tag;
  uint16_t candidate_index;
  uint8_t pair_index;
  uint8_t state; // 0 empty, 1 accepted/in flight, 2 filled in L1
  uint8_t valid;
};

PairEntry pairs[PAIR_COUNT];
TrainEvent events[EVENT_COUNT];
HistoryEntry pc_history[HISTORY_LENGTH];
Request requests[REQUEST_BUCKETS][REQUEST_WAYS];
uint64_t resident[SETS * WAYS];
uint32_t load_clock;
uint32_t decay_clock;
uint32_t history_pos;

inline uint32_t mix32(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}
inline uint16_t pc_class(uint64_t ip) {
  return static_cast<uint16_t>(mix32(ip) & (PC_CLASS_COUNT - 1));
}
inline uint32_t pair_tag(uint16_t current, uint16_t peer) {
  return (static_cast<uint32_t>(current) << PC_CLASS_BITS) | peer;
}
inline uint32_t pair_hash(uint32_t tag) {
  return mix32(tag ^ 0x6a09e667U) & (PAIR_COUNT - 1);
}
inline uint32_t request_hash(uint64_t line) {
  return mix32(line ^ 0x517cc1b727220a95ULL) & (REQUEST_BUCKETS - 1);
}
inline void sat_inc(uint8_t &v) { if (v != 255) ++v; }

int find_request(uint64_t line) {
  Request *bucket = requests[request_hash(line)];
  for (int i = 0; i < REQUEST_WAYS; ++i) {
    Request &r = bucket[i];
    if (r.valid && r.line == line) {
      if (static_cast<uint32_t>(load_clock - r.age) > 512) {
        r.valid = 0;
        r.state = 0;
        continue;
      }
      return i + request_hash(line) * REQUEST_WAYS;
    }
  }
  return -1;
}
Request &request_by_index(int index) {
  return requests[index / REQUEST_WAYS][index % REQUEST_WAYS];
}
Request &allocate_request(uint64_t line) {
  Request *bucket = requests[request_hash(line)];
  int choice = 0;
  uint32_t greatest_age = 0;
  for (int i = 0; i < REQUEST_WAYS; ++i) {
    if (!bucket[i].valid) { choice = i; break; }
    uint32_t age = load_clock - bucket[i].age;
    if (i == 0 || age > greatest_age) {
      greatest_age = age;
      choice = i;
    }
  }
  bucket[choice] = Request{};
  bucket[choice].line = line;
  bucket[choice].age = load_clock;
  bucket[choice].valid = 1;
  return bucket[choice];
}

bool is_resident(uint64_t line) {
  const int set = static_cast<int>(line & (SETS - 1));
  const uint64_t encoded = line + 1;
  const int base = set * WAYS;
  for (int w = 0; w < WAYS; ++w)
    if (resident[base + w] == encoded) return true;
  return false;
}

int find_candidate(PairEntry &p, uint64_t line) {
  for (int i = 0; i < CANDIDATES; ++i)
    if (p.candidate[i].valid && p.candidate[i].line == line) return i;
  return -1;
}

void decay_evidence() {
  for (int p = 0; p < PAIR_COUNT; ++p) {
    if (!pairs[p].valid) continue;
    for (int c = 0; c < CANDIDATES; ++c) {
      Candidate &e = pairs[p].candidate[c];
      if (!e.valid) continue;
      e.support >>= 1;
      e.issued >>= 1;
      e.useful >>= 1;
      e.bad >>= 1;
      if (e.support == 0 && e.issued == 0 && e.useful == 0 && e.bad == 0)
        e.valid = 0;
    }
  }
}

void train_candidate(uint32_t tag, uint8_t pidx, uint64_t line, uint16_t lead) {
  PairEntry &p = pairs[pidx];
  if (!p.valid || p.tag != tag) return;

  int slot = find_candidate(p, line);
  if (slot < 0) {
    int weakest = 0;
    int weakest_score = 0x7fffffff;
    for (int i = 0; i < CANDIDATES; ++i) {
      Candidate &c = p.candidate[i];
      if (!c.valid) { weakest = i; weakest_score = -1; break; }
      int score = 4 * static_cast<int>(c.support) + 2 * static_cast<int>(c.useful)
                - 5 * static_cast<int>(c.bad);
      if (score < weakest_score) { weakest_score = score; weakest = i; }
    }
    slot = weakest;
    p.candidate[slot] = Candidate{};
    p.candidate[slot].valid = 1;
    p.candidate[slot].line = line;
    p.candidate[slot].lead = lead;
    p.candidate[slot].support = 1;
    return;
  }

  Candidate &c = p.candidate[slot];
  uint32_t count = c.support;
  if (count < 255) {
    c.lead = static_cast<uint16_t>((static_cast<uint32_t>(c.lead) * count + lead) / (count + 1));
    sat_inc(c.support);
  }
}

void finish_event(TrainEvent &e) {
  if (!e.active) return;
  for (int i = 0; i < e.count; ++i)
    train_candidate(e.tag, e.pair_index, e.lines[i].line, e.lines[i].lead);
  e.active = 0;
}

void update_training_events(uint64_t demand_line) {
  for (int i = 0; i < EVENT_COUNT; ++i) {
    TrainEvent &e = events[i];
    if (!e.active) continue;
    uint32_t elapsed = load_clock - e.start;
    if (elapsed <= CAPTURE_LOADS) {
      bool found = false;
      for (int j = 0; j < e.count; ++j) {
        if (e.lines[j].line == demand_line) { found = true; break; }
      }
      if (!found && e.count < EVENT_LINES) {
        e.lines[e.count].line = demand_line;
        e.lines[e.count].lead = static_cast<uint16_t>(elapsed);
        ++e.count;
      }
    }
    if (elapsed >= CAPTURE_LOADS) finish_event(e);
  }
}

bool event_active(uint32_t tag, uint8_t pidx) {
  for (int i = 0; i < EVENT_COUNT; ++i)
    if (events[i].active && events[i].tag == tag && events[i].pair_index == pidx)
      return true;
  return false;
}

void start_event(uint32_t tag, uint8_t pidx) {
  if (event_active(tag, pidx)) return;
  int slot = -1;
  for (int i = 0; i < EVENT_COUNT; ++i) {
    if (!events[i].active) { slot = i; break; }
  }
  if (slot < 0) {
    uint32_t oldest = 0;
    for (int i = 0; i < EVENT_COUNT; ++i) {
      uint32_t age = load_clock - events[i].start;
      if (slot < 0 || age > oldest) { slot = i; oldest = age; }
    }
    // Do not turn a truncated window into training evidence.
    events[slot].active = 0;
  }
  TrainEvent &e = events[slot];
  e = TrainEvent{};
  e.tag = tag;
  e.start = load_clock;
  e.pair_index = pidx;
  e.active = 1;
}

void account_demand(uint64_t line, int useful_prefetch) {
  int ri = find_request(line);
  if (ri < 0) return;
  Request &r = request_by_index(ri);
  if (r.pair_index < PAIR_COUNT) {
    PairEntry &p = pairs[r.pair_index];
    if (p.valid && p.tag == r.pair_tag) {
      int ci = find_candidate(p, line);
      if (ci >= 0) {
        if (useful_prefetch && r.state == 2) sat_inc(p.candidate[ci].useful);
        else if (r.state == 1) sat_inc(p.candidate[ci].bad);
      }
    }
  }
  r.valid = 0;
  r.state = 0;
}

void account_eviction(uint64_t line) {
  int ri = find_request(line);
  if (ri < 0) return;
  Request &r = request_by_index(ri);
  if (r.state == 2 && r.pair_index < PAIR_COUNT) {
    PairEntry &p = pairs[r.pair_index];
    if (p.valid && p.tag == r.pair_tag) {
      int ci = find_candidate(p, line);
      if (ci >= 0) sat_inc(p.candidate[ci].bad);
    }
  }
  r.valid = 0;
  r.state = 0;
}

bool get_context(uint16_t current, uint32_t &tag) {
  for (int back = 1; back <= HISTORY_LENGTH; ++back) {
    int pos = static_cast<int>((history_pos + HISTORY_LENGTH - back) % HISTORY_LENGTH);
    if (!pc_history[pos].valid) continue;
    uint16_t peer = pc_history[pos].pc_class;
    if (peer != current) {
      tag = pair_tag(current, peer);
      return true;
    }
  }
  return false;
}

void remember_pc(uint16_t pc) {
  pc_history[history_pos].pc_class = pc;
  pc_history[history_pos].valid = 1;
  history_pos = (history_pos + 1) % HISTORY_LENGTH;
}

void try_prefetch(uint32_t tag, uint8_t pidx, uint64_t current_line) {
  PairEntry &p = pairs[pidx];
  if (!p.valid || p.tag != tag) return;

  int best = -1;
  int best_score = -100000;
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &c = p.candidate[i];
    if (!c.valid || c.support < 2 || c.lead < MIN_LEAD_LOADS) continue;
    if (c.line == current_line || is_resident(c.line) || find_request(c.line) >= 0) continue;
    if (c.issued >= 2 && c.bad > c.useful + 1) continue;
    if (c.last_issue != 0 && static_cast<uint32_t>(load_clock - c.last_issue) < CAPTURE_LOADS)
      continue;
    int score = 6 * static_cast<int>(c.support)
              + static_cast<int>(c.lead / 2)
              + 5 * static_cast<int>(c.useful)
              - 7 * static_cast<int>(c.bad);
    if (score > best_score) { best_score = score; best = i; }
  }
  if (best < 0) return;

  Candidate &c = p.candidate[best];
  if (prefetch_line(c.line << 6, 1) == 0) return;
  Request &r = allocate_request(c.line);
  r.pair_tag = tag;
  r.pair_index = pidx;
  r.candidate_index = static_cast<uint16_t>(best);
  r.state = 1;
  r.age = load_clock;
  c.last_issue = load_clock;
  sat_inc(c.issued);
}
} // namespace

void pf_init() {
  memset(pairs, 0, sizeof(pairs));
  memset(events, 0, sizeof(events));
  memset(pc_history, 0, sizeof(pc_history));
  memset(requests, 0, sizeof(requests));
  memset(resident, 0, sizeof(resident));
  load_clock = 0;
  decay_clock = 0;
  history_pos = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++load_clock;
  if (++decay_clock >= 4096) {
    decay_clock = 0;
    decay_evidence();
  }

  const uint64_t line = addr >> 6;
  account_demand(line, useful_prefetch);
  update_training_events(line);

  const uint16_t current = pc_class(ip);
  uint32_t tag = 0;
  const bool have_context = get_context(current, tag);
  remember_pc(current);

  if (have_context) {
    const uint32_t hash = pair_hash(tag);
    PairEntry &p = pairs[hash];
    if (!p.valid || p.tag != tag) {
      p = PairEntry{};
      p.valid = 1;
      p.tag = tag;
    }
    try_prefetch(tag, static_cast<uint8_t>(hash), line);
    start_event(tag, static_cast<uint8_t>(hash));
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (evicted_addr != 0) account_eviction(evicted_addr >> 6);

  if (set >= 0 && set < SETS && way >= 0 && way < WAYS)
    resident[set * WAYS + way] = line + 1;

  int ri = find_request(line);
  if (prefetch) {
    if (ri >= 0) {
      Request &r = request_by_index(ri);
      r.state = 2;
      r.age = load_clock;
    }
  } else if (ri >= 0) {
    Request &r = request_by_index(ri);
    r.valid = 0;
    r.state = 0;
  }
}