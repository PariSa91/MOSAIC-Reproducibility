#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t WAYS = 12;
constexpr uint32_t PC_ENTRIES = 512;
constexpr uint32_t TRANS_ENTRIES = 2048;
constexpr uint32_t META_ENTRIES = 1024;
constexpr uint32_t GHOST_ENTRIES = 512;
constexpr uint32_t TARGET_ENTRIES = 512;
constexpr uint32_t VALUE_FEATURES = 48;
constexpr uint32_t COST_FEATURES = 16;

struct ShadowSet {
  uint64_t lines[WAYS];
  uint8_t count;
};
struct SetStats {
  uint32_t window_start;
  uint8_t fills;
};
struct PcLast {
  uint64_t ip;
  uint64_t line;
  uint8_t valid;
};
struct Transition {
  uint64_t ip;
  uint64_t source;
  uint64_t target;
  uint8_t confidence;
  uint8_t valid;
};
struct PrefMeta {
  uint64_t line;
  uint32_t expires;
  uint8_t feature;
  uint8_t state; // 1=requested to L1, 2=filled unused, 3=L2-only, 4=used
  uint8_t valid;
};
struct Ghost {
  uint64_t line;
  uint32_t expires;
  uint8_t cost_feature;
  uint8_t valid;
};
struct TargetHistory {
  uint64_t line;
  uint8_t useful;
  uint8_t valid;
};
struct ValueCounter {
  uint8_t useful;
  uint8_t unused;
};
struct CostCounter {
  uint8_t reuse;
  uint8_t no_reuse;
};

ShadowSet shadow[NUM_SETS];
SetStats set_stats[NUM_SETS];
PcLast pc_last[PC_ENTRIES];
Transition transitions[TRANS_ENTRIES];
PrefMeta pref_meta[META_ENTRIES];
Ghost ghosts[GHOST_ENTRIES];
TargetHistory target_history[TARGET_ENTRIES];
ValueCounter value_table[VALUE_FEATURES];
CostCounter cost_table[COST_FEATURES];
uint32_t demand_ordinal;
uint32_t ghost_cursor;

uint32_t mix32(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}

uint32_t pc_index(uint64_t ip) { return mix32(ip) & (PC_ENTRIES - 1); }
uint32_t transition_index(uint64_t ip, uint64_t source) {
  return mix32(ip ^ (source * 0x9e3779b97f4a7c15ULL)) & (TRANS_ENTRIES - 1);
}
uint32_t meta_index(uint64_t line) { return mix32(line) & (META_ENTRIES - 1); }
uint32_t ghost_index(uint64_t line) { return mix32(line ^ 0xd6e8feb86659fd93ULL) & (GHOST_ENTRIES - 1); }
uint32_t target_index(uint64_t line) { return mix32(line ^ 0xa0761d6478bd642fULL) & (TARGET_ENTRIES - 1); }

uint32_t pressure_bucket(uint32_t set) {
  SetStats &s = set_stats[set];
  if (demand_ordinal - s.window_start > 128) {
    s.window_start = demand_ordinal;
    s.fills = 0;
  }
  if (s.fills <= 1) return 0;
  if (s.fills <= 3) return 1;
  if (s.fills <= 7) return 2;
  return 3;
}

int shadow_rank(uint32_t set, uint64_t line) {
  ShadowSet &s = shadow[set];
  for (uint32_t i = 0; i < s.count; ++i)
    if (s.lines[i] == line) return static_cast<int>(i);
  return -1;
}

int shadow_victim_rank(uint32_t set) {
  ShadowSet &s = shadow[set];
  return s.count >= WAYS ? static_cast<int>(WAYS - 1) : -1;
}

uint8_t rank_bucket(int rank) {
  if (rank < 0) return 0;
  if (rank <= 2) return 0;
  if (rank <= 5) return 1;
  if (rank <= 8) return 2;
  return 3;
}

void shadow_remove(uint32_t set, uint64_t line) {
  ShadowSet &s = shadow[set];
  for (uint32_t i = 0; i < s.count; ++i) {
    if (s.lines[i] == line) {
      for (uint32_t j = i + 1; j < s.count; ++j) s.lines[j - 1] = s.lines[j];
      --s.count;
      return;
    }
  }
}

void shadow_touch(uint32_t set, uint64_t line) {
  ShadowSet &s = shadow[set];
  int found = shadow_rank(set, line);
  if (found < 0) return;
  for (int i = found; i > 0; --i) s.lines[i] = s.lines[i - 1];
  s.lines[0] = line;
}

void shadow_insert(uint32_t set, uint64_t line) {
  ShadowSet &s = shadow[set];
  shadow_remove(set, line);
  uint32_t n = s.count;
  if (n >= WAYS) n = WAYS - 1;
  for (uint32_t i = n; i > 0; --i) s.lines[i] = s.lines[i - 1];
  s.lines[0] = line;
  if (s.count < WAYS) ++s.count;
}

uint8_t useful_bucket(uint64_t line) {
  TargetHistory &h = target_history[target_index(line)];
  if (!h.valid || h.line != line) return 0;
  if (h.useful == 0) return 0;
  if (h.useful == 1) return 1;
  return 2;
}

void update_target_history(uint64_t line, bool useful) {
  TargetHistory &h = target_history[target_index(line)];
  if (!h.valid || h.line != line) {
    h.line = line;
    h.useful = 0;
    h.valid = 1;
  }
  if (useful) {
    if (h.useful < 3) ++h.useful;
  } else if (h.useful > 0) {
    --h.useful;
  }
}

uint32_t value_feature(uint32_t pressure, uint8_t rank, uint8_t target) {
  return (pressure * 4 + rank) * 3 + target;
}
uint32_t cost_feature(uint32_t pressure, uint8_t rank) {
  return pressure * 4 + rank;
}

PrefMeta *find_meta(uint64_t line) {
  PrefMeta &m = pref_meta[meta_index(line)];
  return m.valid && m.line == line ? &m : nullptr;
}

void update_value(uint8_t feature, bool useful) {
  if (feature >= VALUE_FEATURES) return;
  ValueCounter &v = value_table[feature];
  if (useful) {
    if (v.useful < 15) ++v.useful;
  } else {
    if (v.unused < 15) ++v.unused;
  }
}

void update_cost(uint8_t feature, bool reused) {
  if (feature >= COST_FEATURES) return;
  CostCounter &c = cost_table[feature];
  if (reused) {
    if (c.reuse < 15) ++c.reuse;
  } else {
    if (c.no_reuse < 15) ++c.no_reuse;
  }
}

void process_ghost_expirations() {
  // Amortize expiry accounting while still resolving every record eventually.
  for (int i = 0; i < 4; ++i) {
    Ghost &g = ghosts[ghost_cursor++ & (GHOST_ENTRIES - 1)];
    if (g.valid && demand_ordinal > g.expires) {
      update_cost(g.cost_feature, false);
      g.valid = 0;
    }
  }
}

void note_demanded_ghost(uint64_t line) {
  Ghost &g = ghosts[ghost_index(line)];
  if (!g.valid || g.line != line) return;
  if (demand_ordinal <= g.expires) update_cost(g.cost_feature, true);
  else update_cost(g.cost_feature, false);
  g.valid = 0;
}

void record_victim(uint64_t line, uint8_t feature, uint32_t lifetime) {
  Ghost &g = ghosts[ghost_index(line)];
  if (g.valid && demand_ordinal > g.expires)
    update_cost(g.cost_feature, false);
  g.line = line;
  g.cost_feature = feature;
  g.expires = demand_ordinal + lifetime;
  g.valid = 1;
}

bool transition_candidate(uint64_t ip, uint64_t line, uint64_t &target) {
  Transition &t = transitions[transition_index(ip, line)];
  if (!t.valid || t.ip != ip || t.source != line || t.confidence < 2) return false;
  if (t.target == line) return false;
  uint64_t distance = t.target > line ? t.target - line : line - t.target;
  if (distance <= 1) return false;
  target = t.target;
  return true;
}

void train_transition(uint64_t ip, uint64_t source, uint64_t target) {
  Transition &t = transitions[transition_index(ip, source)];
  if (!t.valid || t.ip != ip || t.source != source) {
    t.ip = ip;
    t.source = source;
    t.target = target;
    t.confidence = 1;
    t.valid = 1;
  } else if (t.target == target) {
    if (t.confidence < 7) ++t.confidence;
  } else {
    t.target = target;
    t.confidence = 1;
  }
}

bool request_recent(uint64_t line) {
  PrefMeta &m = pref_meta[meta_index(line)];
  if (!m.valid || m.line != line) return false;
  if (m.state == 1 || m.state == 2 || m.state == 4) return true;
  if (m.state == 3 && demand_ordinal <= m.expires) return true;
  m.valid = 0;
  return false;
}

void issue_candidate(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line & (NUM_SETS - 1));
  if (shadow_rank(set, line) >= 0 || request_recent(line)) return;

  const uint32_t pressure = pressure_bucket(set);
  const int predicted_rank = shadow_victim_rank(set);
  const bool has_victim = predicted_rank >= 0;
  const uint8_t rb = rank_bucket(predicted_rank);
  const uint8_t tb = useful_bucket(line);
  const uint32_t vf = value_feature(pressure, rb, tb);
  const uint32_t cf = cost_feature(pressure, rb);
  const ValueCounter &v = value_table[vf];
  const double p_use = (2.0 + v.useful) / (3.0 + v.useful + v.unused);

  double p_cost = 0.0;
  if (has_victim) {
    const CostCounter &c = cost_table[cf];
    p_cost = (1.0 + c.reuse) / (5.0 + c.reuse + c.no_reuse);
  }

  int fill_l1 = 0;
  if (!has_victim || p_use > p_cost + 0.08) {
    fill_l1 = 1;
  } else if (p_use > 0.62 && p_cost >= 0.40) {
    // Preserve the L1 set: a sufficiently promising target may still be
    // brought closer through L2 when its expected victim cost is high.
    fill_l1 = 0;
  } else {
    return;
  }

  const int accepted = prefetch_line(line << 6, fill_l1);
  if (!accepted) return;

  PrefMeta &m = pref_meta[meta_index(line)];
  m.line = line;
  m.feature = static_cast<uint8_t>(vf);
  m.state = fill_l1 ? 1 : 3;
  m.expires = demand_ordinal + 96;
  m.valid = 1;
}
} // namespace

void pf_init() {
  memset(shadow, 0, sizeof(shadow));
  memset(set_stats, 0, sizeof(set_stats));
  memset(pc_last, 0, sizeof(pc_last));
  memset(transitions, 0, sizeof(transitions));
  memset(pref_meta, 0, sizeof(pref_meta));
  memset(ghosts, 0, sizeof(ghosts));
  memset(target_history, 0, sizeof(target_history));
  memset(value_table, 0, sizeof(value_table));
  memset(cost_table, 0, sizeof(cost_table));
  demand_ordinal = 0;
  ghost_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++demand_ordinal;
  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line & (NUM_SETS - 1));

  note_demanded_ghost(line);
  process_ghost_expirations();
  shadow_touch(set, line);

  PrefMeta *m = find_meta(line);
  if (useful_prefetch && m && m->state == 2) {
    update_value(m->feature, true);
    update_target_history(line, true);
    m->state = 4;
  }

  uint64_t candidate = 0;
  const bool have_candidate = transition_candidate(ip, line, candidate);

  PcLast &p = pc_last[pc_index(ip)];
  if (p.valid && p.ip == ip) train_transition(ip, p.line, line);
  p.ip = ip;
  p.line = line;
  p.valid = 1;

  if (have_candidate) issue_candidate(candidate);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)way;
  const uint64_t line = addr >> 6;
  const uint32_t actual_set = static_cast<uint32_t>(set) & (NUM_SETS - 1);
  const uint32_t pressure = pressure_bucket(actual_set);
  int victim_rank = -1;

  if (evicted_addr != 0) {
    const uint64_t victim = evicted_addr >> 6;
    victim_rank = shadow_rank(actual_set, victim);
    PrefMeta *victim_meta = find_meta(victim);
    if (victim_meta) {
      if (victim_meta->state == 2) {
        update_value(victim_meta->feature, false);
        update_target_history(victim, false);
      }
      victim_meta->valid = 0;
    }
    const uint8_t rb = rank_bucket(victim_rank);
    const uint8_t cf = static_cast<uint8_t>(cost_feature(pressure, rb));
    uint32_t lifetime = 16 + (3 - pressure) * 8 + (3 - rb) * 12;
    record_victim(victim, cf, lifetime);
    shadow_remove(actual_set, victim);
  }

  PrefMeta *line_meta = find_meta(line);
  if (prefetch) {
    if (line_meta && line_meta->state == 1) {
      const uint8_t rb = rank_bucket(victim_rank >= 0 ? victim_rank : shadow_victim_rank(actual_set));
      const uint8_t tb = useful_bucket(line);
      line_meta->feature = static_cast<uint8_t>(value_feature(pressure, rb, tb));
      line_meta->state = 2;
    }
  } else if (line_meta && line_meta->state != 4) {
    line_meta->valid = 0;
  }

  shadow_insert(actual_set, line);
  SetStats &s = set_stats[actual_set];
  if (demand_ordinal - s.window_start > 128) {
    s.window_start = demand_ordinal;
    s.fills = 0;
  }
  if (s.fills < 255) ++s.fills;
}