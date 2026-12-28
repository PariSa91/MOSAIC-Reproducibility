#include "pf_api.h"

namespace {
constexpr int SIG_ENTRIES = 256;
constexpr int CANDIDATES = 3;
constexpr int REQUEST_ENTRIES = 128;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr int HISTORY_LENGTH = 8;
constexpr int ACTIVE_CONTEXTS = 16;
constexpr int WINDOW_LOADS = 20;
constexpr int OBSERVED_LINES = 4;
static const int LEAD_MARGIN = 3;

constexpr uint64_t HISTORY_MASK = (uint64_t(1) << (5 * HISTORY_LENGTH)) - 1;

struct Candidate {
  uint64_t line;
  uint8_t support;
  uint8_t lead;
  uint8_t fill_delay;
  uint8_t issued;
  uint8_t useful;
  uint8_t bad;
  uint8_t valid;
};
struct SignatureEntry {
  uint64_t key;
  uint8_t valid;
  Candidate candidate[CANDIDATES];
};
struct Request {
  uint64_t line;
  uint32_t issue_clock;
  uint32_t fill_clock;
  uint64_t key;
  uint8_t candidate;
  uint8_t state; // 0 empty, 1 awaiting fill, 2 filled in L1
};
struct ObservedLine {
  uint64_t line;
  uint8_t lead;
  uint8_t valid;
};
struct Collector {
  uint64_t key;
  uint64_t trigger_line;
  uint32_t start_clock;
  uint8_t age;
  uint8_t valid;
  ObservedLine lines[OBSERVED_LINES];
};

SignatureEntry signatures[SIG_ENTRIES];
Request requests[REQUEST_ENTRIES];
Collector collectors[ACTIVE_CONTEXTS];
uint64_t resident[SETS * WAYS];
uint64_t history;
uint32_t load_clock;
uint8_t history_count;

inline uint32_t sig_index(uint64_t key) {
  key ^= key >> 23;
  key *= 0x9e3779b97f4a7c15ULL;
  key ^= key >> 29;
  return static_cast<uint32_t>(key) & (SIG_ENTRIES - 1);
}
inline uint32_t req_index(uint64_t line) {
  uint64_t x = line ^ (line >> 19) ^ (line >> 37);
  x *= 0x9e3779b97f4a7c15ULL;
  return static_cast<uint32_t>(x >> 32) & (REQUEST_ENTRIES - 1);
}
inline void sat_inc(uint8_t &v) {
  if (v != 255) ++v;
}

SignatureEntry &get_signature(uint64_t key) {
  SignatureEntry &e = signatures[sig_index(key)];
  if (!e.valid || e.key != key) {
    memset(&e, 0, sizeof(e));
    e.key = key;
    e.valid = 1;
  }
  return e;
}

int find_candidate(SignatureEntry &e, uint64_t line) {
  for (int i = 0; i < CANDIDATES; ++i)
    if (e.candidate[i].valid && e.candidate[i].line == line) return i;
  return -1;
}

int find_request(uint64_t line) {
  const uint32_t i = req_index(line);
  Request &r = requests[i];
  if (r.state == 0 || r.line != line) return -1;
  if (static_cast<uint32_t>(load_clock - r.issue_clock) > 512) {
    r.state = 0;
    return -1;
  }
  return static_cast<int>(i);
}

bool is_resident(uint64_t line) {
  const int set = static_cast<int>(line & (SETS - 1));
  const uint64_t encoded = line + 1;
  const int base = set * WAYS;
  for (int w = 0; w < WAYS; ++w)
    if (resident[base + w] == encoded) return true;
  return false;
}

void add_observation(Collector &ctx, uint64_t line) {
  if (line == ctx.trigger_line) return;
  for (int i = 0; i < OBSERVED_LINES; ++i) {
    ObservedLine &o = ctx.lines[i];
    if (o.valid && o.line == line) return;
  }
  for (int i = 0; i < OBSERVED_LINES; ++i) {
    ObservedLine &o = ctx.lines[i];
    if (!o.valid) {
      o.line = line;
      o.lead = ctx.age;
      o.valid = 1;
      return;
    }
  }
}

void commit_collector(Collector &ctx) {
  SignatureEntry &e = get_signature(ctx.key);
  for (int n = 0; n < OBSERVED_LINES; ++n) {
    const ObservedLine &o = ctx.lines[n];
    if (!o.valid) continue;
    int slot = find_candidate(e, o.line);
    if (slot < 0) {
      int weakest = 0;
      for (int i = 0; i < CANDIDATES; ++i) {
        if (!e.candidate[i].valid) { weakest = i; break; }
        if (e.candidate[i].support < e.candidate[weakest].support) weakest = i;
      }
      slot = weakest;
      memset(&e.candidate[slot], 0, sizeof(e.candidate[slot]));
      e.candidate[slot].line = o.line;
      e.candidate[slot].lead = o.lead;
      e.candidate[slot].valid = 1;
    }
    Candidate &c = e.candidate[slot];
    if (c.support == 0) c.lead = o.lead;
    else c.lead = static_cast<uint8_t>((3 * static_cast<int>(c.lead) + o.lead + 2) / 4);
    sat_inc(c.support);
  }
  ctx.valid = 0;
}

void update_collectors(uint64_t line) {
  for (int i = 0; i < ACTIVE_CONTEXTS; ++i) {
    Collector &ctx = collectors[i];
    if (!ctx.valid) continue;
    if (ctx.age < 255) ++ctx.age;
    add_observation(ctx, line);
    if (ctx.age >= WINDOW_LOADS) commit_collector(ctx);
  }
}

void start_collector(uint64_t key, uint64_t line) {
  int slot = -1;
  for (int i = 0; i < ACTIVE_CONTEXTS; ++i) {
    if (!collectors[i].valid) { slot = i; break; }
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < ACTIVE_CONTEXTS; ++i)
      if (collectors[i].age > collectors[slot].age) slot = i;
    commit_collector(collectors[slot]);
  }
  Collector &ctx = collectors[slot];
  memset(&ctx, 0, sizeof(ctx));
  ctx.key = key;
  ctx.trigger_line = line;
  ctx.start_clock = load_clock;
  ctx.valid = 1;
}

void note_useful(uint64_t line) {
  const int ri = find_request(line);
  if (ri < 0) return;
  Request &r = requests[ri];
  if (r.state != 2) return;
  const uint32_t fill_delay = static_cast<uint32_t>(r.fill_clock - r.issue_clock);
  const uint32_t use_delay = static_cast<uint32_t>(load_clock - r.fill_clock);
  (void)use_delay;
  const uint32_t si = sig_index(r.key);
  SignatureEntry &e = signatures[si];
  if (e.valid && e.key == r.key && r.candidate < CANDIDATES) {
    Candidate &c = e.candidate[r.candidate];
    if (c.valid && c.line == line) {
      sat_inc(c.useful);
      const uint8_t d = static_cast<uint8_t>(std::min<uint32_t>(31, fill_delay));
      c.fill_delay = c.fill_delay == 0 ? d : static_cast<uint8_t>((3 * c.fill_delay + d + 2) / 4);
    }
  }
  r.state = 0;
}

uint64_t make_signature(int cache_hit, uint64_t line) {
  const uint64_t set_group = (line & (SETS - 1)) >> 2; // 16 coarse set groups
  const uint64_t symbol = (static_cast<uint64_t>(cache_hit == 0) << 4) | set_group;
  history = ((history << 5) | symbol) & HISTORY_MASK;
  if (history_count < HISTORY_LENGTH) ++history_count;
  return history;
}

void issue_candidate(uint64_t key, uint64_t current_line) {
  SignatureEntry &e = get_signature(key);
  int best = -1;
  int best_score = -100000;
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &c = e.candidate[i];
    if (!c.valid || c.support < 2 || c.line == current_line) continue;
    if (is_resident(c.line) || find_request(c.line) >= 0) continue;
    const int required = (c.fill_delay == 0 ? LEAD_MARGIN + 2 : c.fill_delay + LEAD_MARGIN);
    if (static_cast<int>(c.lead) < required) continue;
    if (c.issued >= 3 && c.bad >= static_cast<uint8_t>(c.useful + 2)) continue;
    int score = 8 * static_cast<int>(c.support) + 4 * static_cast<int>(c.useful);
    score -= 5 * static_cast<int>(c.bad);
    score -= static_cast<int>(c.fill_delay);
    if (score > best_score) { best_score = score; best = i; }
  }
  if (best < 0) return;

  Candidate &c = e.candidate[best];
  if (prefetch_line(c.line << 6, 1) == 0) return;
  Request &r = requests[req_index(c.line)];
  r.line = c.line;
  r.issue_clock = load_clock;
  r.fill_clock = 0;
  r.key = key;
  r.candidate = static_cast<uint8_t>(best);
  r.state = 1;
  sat_inc(c.issued);
}
} // namespace

void pf_init() {
  memset(signatures, 0, sizeof(signatures));
  memset(requests, 0, sizeof(requests));
  memset(collectors, 0, sizeof(collectors));
  memset(resident, 0, sizeof(resident));
  history = 0;
  load_clock = 0;
  history_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) note_useful(line);
  update_collectors(line);

  const uint64_t key = make_signature(cache_hit, line);
  if (history_count == HISTORY_LENGTH) issue_candidate(key, line);
  if (!cache_hit) start_collector(key, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set >= 0 && set < SETS && way >= 0 && way < WAYS) {
    const int slot = set * WAYS + way;
    if (evicted_addr != 0) {
      const uint64_t old_line = evicted_addr >> 6;
      if (resident[slot] == old_line + 1 || resident[slot] == 0)
        resident[slot] = 0;
    }
    resident[slot] = line + 1;
  }

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int ri = find_request(old_line);
    if (ri >= 0 && requests[ri].state == 2) {
      Request &r = requests[ri];
      SignatureEntry &e = signatures[sig_index(r.key)];
      if (e.valid && e.key == r.key && r.candidate < CANDIDATES) {
        Candidate &c = e.candidate[r.candidate];
        if (c.valid && c.line == old_line) sat_inc(c.bad);
      }
      r.state = 0;
    }
  }

  if (prefetch) {
    const int ri = find_request(line);
    if (ri >= 0 && requests[ri].state == 1) {
      requests[ri].state = 2;
      requests[ri].fill_clock = load_clock;
    } else if (ri >= 0 && requests[ri].state == 2) {
      requests[ri].fill_clock = load_clock;
    }
  } else {
    const int ri = find_request(line);
    if (ri >= 0 && requests[ri].state == 1) requests[ri].state = 0;
  }
}