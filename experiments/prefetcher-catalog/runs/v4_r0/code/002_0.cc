#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int WAYS = 12;
constexpr int CONTEXTS_PER_SET = 8;
constexpr int FUTURE = 4;
constexpr int TARGETS = 2;
constexpr int OUTSTANDING = 256;
#define MIN_SUPPORT 3

struct Target {
  uint64_t line;
  uint32_t lead_sum;
  uint16_t count;
  uint8_t bad;
  bool valid;
};
struct Context {
  uint16_t signature;
  uint16_t observations;
  uint32_t stamp;
  Target target[TARGETS];
  bool valid;
};
struct Pending {
  uint64_t source_line;
  uint16_t signature;
  uint8_t age;
  bool valid;
};
struct SetState {
  uint64_t lines[WAYS];
  uint8_t rank[WAYS];
  bool valid[WAYS];
  uint8_t outcome_history;
  uint8_t rank_history;
  Pending pending[FUTURE];
};
struct Outstanding {
  uint64_t line;
  bool used;
  bool filled;
  bool valid;
};

SetState sets[NUM_SETS];
Context contexts[NUM_SETS][CONTEXTS_PER_SET];
Outstanding outstanding[OUTSTANDING];
uint32_t clock_stamp;
uint32_t outstanding_cursor;

uint16_t make_signature(const SetState &s) {
  unsigned counts[4] = {0, 0, 0, 0};
  for (int i = 0; i < 4; ++i)
    ++counts[(s.rank_history >> (2 * i)) & 3];
  uint16_t histogram = 0;
  for (int i = 0; i < 4; ++i)
    histogram |= static_cast<uint16_t>(std::min(counts[i], 3u)) << (2 * i);
  return static_cast<uint16_t>((histogram << 4) | (s.outcome_history & 0x0f));
}

int find_way(int set, uint64_t line) {
  for (int w = 0; w < WAYS; ++w)
    if (sets[set].valid[w] && sets[set].lines[w] == line) return w;
  return -1;
}

bool resident(int set, uint64_t line) { return find_way(set, line) >= 0; }

void touch_way(int set, int way) {
  SetState &s = sets[set];
  if (way < 0 || way >= WAYS || !s.valid[way]) return;
  const uint8_t old_rank = s.rank[way];
  for (int w = 0; w < WAYS; ++w)
    if (w != way && s.valid[w] && s.rank[w] < old_rank) ++s.rank[w];
  s.rank[way] = 0;
}

void install_line(int set, int way, uint64_t line) {
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= WAYS) return;
  SetState &s = sets[set];
  if (s.valid[way]) {
    const uint8_t old_rank = s.rank[way];
    for (int w = 0; w < WAYS; ++w)
      if (w != way && s.valid[w] && s.rank[w] > old_rank) --s.rank[w];
  }
  for (int w = 0; w < WAYS; ++w)
    if (w != way && s.valid[w] && s.rank[w] < WAYS - 1) ++s.rank[w];
  s.lines[way] = line;
  s.valid[way] = true;
  s.rank[way] = 0;
}

Context *find_context(int set, uint16_t signature, bool create) {
  Context *empty = nullptr;
  Context *oldest = nullptr;
  for (int i = 0; i < CONTEXTS_PER_SET; ++i) {
    Context &c = contexts[set][i];
    if (c.valid && c.signature == signature) {
      c.stamp = ++clock_stamp;
      return &c;
    }
    if (!c.valid && !empty) empty = &c;
    if (c.valid && (!oldest || c.stamp < oldest->stamp)) oldest = &c;
  }
  if (!create) return nullptr;
  Context *c = empty ? empty : oldest;
  if (!c) return nullptr;
  std::memset(c, 0, sizeof(*c));
  c->valid = true;
  c->signature = signature;
  c->stamp = ++clock_stamp;
  return c;
}

void train_target(int set, uint16_t signature, uint64_t line, int lead) {
  Context *c = find_context(set, signature, false);
  if (!c) return;
  int slot = -1;
  for (int i = 0; i < TARGETS; ++i)
    if (c->target[i].valid && c->target[i].line == line) slot = i;
  if (slot < 0) {
    for (int i = 0; i < TARGETS; ++i)
      if (!c->target[i].valid) { slot = i; break; }
  }
  if (slot < 0) {
    int weakest = c->target[0].count <= c->target[1].count ? 0 : 1;
    const uint32_t replace_limit = std::max<uint32_t>(1, c->observations / 8);
    if (c->target[weakest].count > replace_limit) return;
    slot = weakest;
    std::memset(&c->target[slot], 0, sizeof(Target));
  }
  Target &t = c->target[slot];
  if (!t.valid) {
    t.valid = true;
    t.line = line;
  }
  if (t.count != 65535) ++t.count;
  t.lead_sum += static_cast<uint32_t>(lead);
}

void feedback_line(uint64_t line, bool penalize) {
  for (int s = 0; s < NUM_SETS; ++s) {
    for (int i = 0; i < CONTEXTS_PER_SET; ++i) {
      Context &c = contexts[s][i];
      if (!c.valid) continue;
      for (int t = 0; t < TARGETS; ++t) {
        Target &x = c.target[t];
        if (!x.valid || x.line != line) continue;
        if (penalize) {
          if (x.bad < 15) ++x.bad;
        } else if (x.bad) {
          --x.bad;
        }
      }
    }
  }
}

int find_outstanding(uint64_t line) {
  for (int i = 0; i < OUTSTANDING; ++i)
    if (outstanding[i].valid && outstanding[i].line == line) return i;
  return -1;
}

void remember_request(uint64_t line) {
  int existing = find_outstanding(line);
  int slot = existing;
  if (slot < 0) {
    for (int i = 0; i < OUTSTANDING; ++i)
      if (!outstanding[i].valid) { slot = i; break; }
  }
  if (slot < 0) {
    slot = outstanding_cursor++ % OUTSTANDING;
  }
  outstanding[slot] = {line, false, false, true};
}

} // namespace

void pf_init() {
  std::memset(sets, 0, sizeof(sets));
  std::memset(contexts, 0, sizeof(contexts));
  std::memset(outstanding, 0, sizeof(outstanding));
  clock_stamp = 0;
  outstanding_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & (NUM_SETS - 1));
  SetState &s = sets[set];
  const int way = find_way(set, line);
  int rank_class = 3;
  if (cache_hit && way >= 0) {
    rank_class = std::min<int>(2, s.rank[way] / 4);
    touch_way(set, way);
  } else if (cache_hit) {
    rank_class = 1;
  }

  const uint16_t signature = make_signature(s);
  for (int i = 0; i < FUTURE; ++i) {
    Pending &p = s.pending[i];
    if (!p.valid) continue;
    ++p.age;
    if (line != p.source_line)
      train_target(set, p.signature, line, p.age);
    if (p.age >= FUTURE) p.valid = false;
  }

  Context *c = find_context(set, signature, true);
  if (c && c->observations != 65535) ++c->observations;

  int best = -1;
  uint32_t best_score = 0;
  int best_lead = 0;
  if (c) {
    for (int i = 0; i < TARGETS; ++i) {
      Target &t = c->target[i];
      if (!t.valid || t.line == line) continue;
      const uint32_t adjusted = t.count > 2u * t.bad ? t.count - 2u * t.bad : 0;
      if (adjusted < MIN_SUPPORT) continue;
      const uint32_t denominator = std::max<uint32_t>(1, static_cast<uint32_t>(c->observations) * FUTURE);
      if (adjusted * 100u < denominator * 40u) continue;
      const int lead = t.count ? static_cast<int>(t.lead_sum / t.count) : 1;
      const int target_set = static_cast<int>(t.line & (NUM_SETS - 1));
      if (target_set != set || resident(set, t.line) || find_outstanding(t.line) >= 0) continue;
      if (adjusted > best_score) {
        best = i;
        best_score = adjusted;
        best_lead = lead;
      }
    }
  }

  if (best >= 0) {
    const uint64_t target_line = c->target[best].line;
    const int fill_l1 = best_lead <= 2 ? 1 : 0;
    if (prefetch_line(target_line << 6, fill_l1) != 0)
      remember_request(target_line);
  }

  if (useful_prefetch) {
    const int oi = find_outstanding(line);
    if (oi >= 0) outstanding[oi].used = true;
    feedback_line(line, false);
  }
  const int oi = find_outstanding(line);
  if (oi >= 0 && useful_prefetch) outstanding[oi].used = true;

  s.outcome_history = static_cast<uint8_t>(((s.outcome_history << 1) | (cache_hit ? 1 : 0)) & 0x0f);
  s.rank_history = static_cast<uint8_t>((s.rank_history >> 2) | ((rank_class & 3) << 6));

  int pending_slot = -1;
  for (int i = 0; i < FUTURE; ++i)
    if (!s.pending[i].valid) { pending_slot = i; break; }
  if (pending_slot < 0) pending_slot = 0;
  s.pending[pending_slot] = {line, signature, 0, true};
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int oi = find_outstanding(evicted_line);
    if (oi >= 0) {
      if (outstanding[oi].filled && !outstanding[oi].used)
        feedback_line(evicted_line, true);
      outstanding[oi].valid = false;
    }
  }
  install_line(set, way, line);
  const int oi = find_outstanding(line);
  if (prefetch) {
    if (oi >= 0) outstanding[oi].filled = true;
    else {
      remember_request(line);
      const int ni = find_outstanding(line);
      if (ni >= 0) outstanding[ni].filled = true;
    }
  }
}