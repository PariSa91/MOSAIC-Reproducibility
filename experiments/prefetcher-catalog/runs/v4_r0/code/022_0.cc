#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 128;
constexpr int CANDIDATES = 6;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int REQUESTS = 256;
constexpr int VICTIMS = 256;
static const int PREFETCH_LEAD = 12;

struct Candidate {
  uint64_t line;
  uint32_t last;
  uint16_t interval;
  uint8_t repeats;
  uint8_t valid;
};
struct PcEntry {
  uint64_t tag;
  uint8_t valid;
  Candidate candidate[CANDIDATES];
};
struct SetFeedback {
  uint8_t misses;
  uint8_t useful;
  uint8_t waste;
  uint8_t returned;
};
struct Request {
  uint64_t line;
  uint32_t age;
  uint8_t pc;
  uint8_t set;
  uint8_t state; // 0 empty, 1 accepted/in flight, 2 filled in L1
};
struct Victim {
  uint64_t line;
  uint8_t set;
  uint8_t valid;
};

PcEntry pc_table[PC_ENTRIES];
SetFeedback set_feedback[SETS];
Request requests[REQUESTS];
Victim victims[VICTIMS];
uint64_t resident[SETS * WAYS];
uint32_t load_clock;
uint32_t decay_clock;

inline uint32_t mix32(uint64_t x) {
  x ^= x >> 17;
  x *= 0x9e3779b97f4a7c15ULL;
  x ^= x >> 29;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 32;
  return static_cast<uint32_t>(x);
}
inline uint32_t request_index(uint64_t line) {
  return mix32(line ^ 0x517cc1b727220a95ULL) & (REQUESTS - 1);
}
inline uint32_t victim_index(uint64_t line) {
  return mix32(line ^ 0x6a09e667f3bcc909ULL) & (VICTIMS - 1);
}
inline void sat_inc(uint8_t &v) { if (v != 255) ++v; }

int find_request(uint64_t line) {
  Request &r = requests[request_index(line)];
  if (r.state == 0 || r.line != line) return -1;
  if (static_cast<uint32_t>(load_clock - r.age) > 2048) {
    r.state = 0;
    return -1;
  }
  return static_cast<int>(request_index(line));
}

bool is_resident(uint64_t line) {
  const int set = static_cast<int>(line & (SETS - 1));
  const uint64_t encoded = line + 1;
  const int base = set * WAYS;
  for (int way = 0; way < WAYS; ++way)
    if (resident[base + way] == encoded) return true;
  return false;
}

int find_candidate(PcEntry &p, uint64_t line) {
  for (int i = 0; i < CANDIDATES; ++i)
    if (p.candidate[i].valid && p.candidate[i].line == line) return i;
  return -1;
}

void observe_line(PcEntry &p, uint64_t line) {
  int slot = find_candidate(p, line);
  if (slot < 0) {
    int empty = -1;
    int oldest = 0;
    uint32_t greatest_age = 0;
    for (int i = 0; i < CANDIDATES; ++i) {
      Candidate &c = p.candidate[i];
      if (!c.valid) { empty = i; break; }
      const uint32_t age = load_clock - c.last;
      if (age >= greatest_age) { greatest_age = age; oldest = i; }
    }
    slot = (empty >= 0) ? empty : oldest;
    Candidate &c = p.candidate[slot];
    c = Candidate{};
    c.line = line;
    c.last = load_clock;
    c.valid = 1;
    return;
  }

  Candidate &c = p.candidate[slot];
  uint32_t gap = load_clock - c.last;
  if (gap != 0) {
    if (gap > 65535) gap = 65535;
    if (c.interval == 0) c.interval = static_cast<uint16_t>(gap);
    else c.interval = static_cast<uint16_t>((3u * c.interval + gap) / 4u);
    if (c.repeats != 255) ++c.repeats;
  }
  c.last = load_clock;
}

void decay_feedback() {
  for (int s = 0; s < SETS; ++s) {
    set_feedback[s].misses >>= 1;
    set_feedback[s].useful >>= 1;
    set_feedback[s].waste >>= 1;
    set_feedback[s].returned >>= 1;
  }
}

void note_useful(uint64_t line) {
  const int ri = find_request(line);
  if (ri < 0) return;
  Request &r = requests[ri];
  if (r.state == 2) sat_inc(set_feedback[r.set].useful);
  r.state = 0;
}

void note_victim_return(uint64_t line) {
  Victim &v = victims[victim_index(line)];
  if (v.valid && v.line == line) {
    sat_inc(set_feedback[v.set].returned);
    v.valid = 0;
  }
}

// Positive evidence includes demand pressure and prior useful fills; waste and
// returned displaced lines express the cost of using this target set.
int set_signal(int set) {
  const SetFeedback &f = set_feedback[set];
  int value = static_cast<int>(f.misses) / 8;
  if (value > 4) value = 4;
  int useful = 2 * static_cast<int>(f.useful);
  if (useful > 4) useful = 4;
  value += useful;
  value -= 3 * static_cast<int>(f.waste);
  value -= 4 * static_cast<int>(f.returned);
  if (value < -12) value = -12;
  if (value > 8) value = 8;
  return value;
}

void expire_or_mark_demand(uint64_t line, bool useful) {
  if (useful) note_useful(line);
  else {
    const int ri = find_request(line);
    if (ri >= 0 && requests[ri].state == 1) requests[ri].state = 0;
  }
  note_victim_return(line);
}
} // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(set_feedback, 0, sizeof(set_feedback));
  memset(requests, 0, sizeof(requests));
  memset(victims, 0, sizeof(victims));
  memset(resident, 0, sizeof(resident));
  load_clock = 0;
  decay_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++load_clock;
  if (++decay_clock >= 1024) {
    decay_clock = 0;
    decay_feedback();
  }

  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & (SETS - 1));
  if (!cache_hit) sat_inc(set_feedback[set].misses);
  expire_or_mark_demand(line, useful_prefetch != 0);

  const uint32_t pidx = mix32(ip) & (PC_ENTRIES - 1);
  PcEntry &p = pc_table[pidx];
  if (!p.valid || p.tag != ip) {
    memset(&p, 0, sizeof(p));
    p.tag = ip;
    p.valid = 1;
  }

  // Evaluate this PC's exact-line recurrence history before recording the
  // current demand, so the just-accessed line cannot predict itself.
  int best = -1;
  int best_score = -100000;
  for (int i = 0; i < CANDIDATES; ++i) {
    const Candidate &c = p.candidate[i];
    if (!c.valid || c.line == line || c.interval == 0 || c.repeats < 2) continue;
    if (is_resident(c.line) || find_request(c.line) >= 0) continue;

    const uint32_t elapsed = load_clock - c.last;
    const uint32_t period = c.interval;
    const uint32_t phase = elapsed % period;
    const uint32_t remaining = period - phase;
    const uint32_t low = static_cast<uint32_t>(PREFETCH_LEAD / 2);
    const uint32_t high = static_cast<uint32_t>(3 * PREFETCH_LEAD);
    if (remaining < low || remaining > high) continue;

    int timing = 8 - static_cast<int>((remaining * 8u) / (high + 1u));
    if (timing < 0) timing = 0;
    if (timing > 8) timing = 8;
    int confidence = static_cast<int>(c.repeats);
    if (confidence > 7) confidence = 7;
    const int score = 2 * confidence + timing + set_signal(static_cast<int>(c.line & (SETS - 1)));
    if (score > best_score) {
      best_score = score;
      best = i;
    }
  }

  if (best >= 0 && best_score >= 6) {
    const uint64_t target = p.candidate[best].line;
    if (prefetch_line(target << 6, 1) != 0) {
      Request &r = requests[request_index(target)];
      r.line = target;
      r.age = load_clock;
      r.pc = static_cast<uint8_t>(pidx);
      r.set = static_cast<uint8_t>(target & (SETS - 1));
      r.state = 1;
    }
  }

  observe_line(p, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  const bool valid_set = set >= 0 && set < SETS;
  const bool valid_way = way >= 0 && way < WAYS;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int ri = find_request(old_line);
    if (ri >= 0 && requests[ri].state == 2) {
      sat_inc(set_feedback[requests[ri].set].waste);
      requests[ri].state = 0;
    }
    if (prefetch && valid_set) {
      Victim &v = victims[victim_index(old_line)];
      v.line = old_line;
      v.set = static_cast<uint8_t>(set);
      v.valid = 1;
    }
  }

  if (valid_set && valid_way)
    resident[set * WAYS + way] = line + 1;

  if (prefetch) {
    const int ri = find_request(line);
    if (ri >= 0) requests[ri].state = 2;
  } else {
    const int ri = find_request(line);
    if (ri >= 0) requests[ri].state = 0;
  }
}