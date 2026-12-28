#include "pf_api.h"

namespace {
#define EDGE_MIN_SUPPORT 2

constexpr unsigned NODE_COUNT = 512;
constexpr unsigned EDGE_COUNT = 512;
constexpr unsigned PENDING_COUNT = 128;
constexpr unsigned ACTIVE_COUNT = 128;
constexpr unsigned HISTORY_COUNT = 16;
constexpr unsigned RECENT_COUNT = 128;
constexpr unsigned FILL_WINDOW = 12;
constexpr uint32_t PENDING_TTL = 64;
constexpr uint32_t ACTIVE_TTL = 256;
constexpr uint32_t RECENT_TTL = 64;
constexpr int MAX_ISSUES_PER_LOAD = 2;

struct Node {
  uint64_t line;
  uint8_t valid;
  uint8_t demanded;
};

struct Edge {
  uint64_t source;
  uint64_t target;
  int16_t score;
  uint8_t support;
  uint8_t demand_fill_support;
  uint8_t prefetch_fill_support;
  uint8_t valid;
};

struct Pending {
  uint64_t source;
  uint64_t target;
  uint32_t fill_stamp;
  uint8_t prefetch_fill;
  uint8_t valid;
};

struct Active {
  uint64_t source;
  uint64_t target;
  uint32_t demand_stamp;
  uint16_t edge_index;
  uint8_t pc_class;
  uint8_t state; // 1: request in flight, 2: prefetched line resident
  uint8_t valid;
};

struct FillHistory {
  uint64_t line;
  uint32_t stamp;
  uint8_t valid;
};

struct RecentRequest {
  uint64_t line;
  uint32_t demand_stamp;
  uint8_t valid;
};

Node nodes[NODE_COUNT];
Edge edges[EDGE_COUNT];
Pending pending[PENDING_COUNT];
Active active[ACTIVE_COUNT];
FillHistory fill_history[HISTORY_COUNT];
RecentRequest recent[RECENT_COUNT];
uint8_t class_cost[64];
uint32_t demand_count;
uint32_t fill_count;
unsigned history_cursor;
unsigned pending_cursor;
unsigned active_cursor;
unsigned recent_cursor;

uint32_t mix32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

uint32_t fold64(uint64_t x) {
  return mix32(static_cast<uint32_t>(x) ^ static_cast<uint32_t>(x >> 32));
}

unsigned node_index(uint64_t line) {
  return fold64(line) & (NODE_COUNT - 1);
}

Node *find_node(uint64_t line) {
  Node &n = nodes[node_index(line)];
  return n.valid && n.line == line ? &n : nullptr;
}

Node &record_demand(uint64_t line) {
  Node &n = nodes[node_index(line)];
  if (!n.valid || n.line != line) {
    n.line = line;
    n.valid = 1;
    n.demanded = 0;
  }
  n.demanded = 1;
  return n;
}

unsigned edge_index(uint64_t source, uint64_t target) {
  uint32_t h = fold64(source) ^ (fold64(target) * 0x9e3779b9U);
  return mix32(h) & (EDGE_COUNT - 1);
}

Edge &get_edge(uint64_t source, uint64_t target) {
  Edge &e = edges[edge_index(source, target)];
  if (!e.valid || e.source != source || e.target != target) {
    e.source = source;
    e.target = target;
    e.score = 0;
    e.support = 0;
    e.demand_fill_support = 0;
    e.prefetch_fill_support = 0;
    e.valid = 1;
  }
  return e;
}

bool edge_matches(unsigned index, uint64_t source, uint64_t target) {
  const Edge &e = edges[index];
  return e.valid && e.source == source && e.target == target;
}

void adjust_score(Edge &e, int delta) {
  int value = static_cast<int>(e.score) + delta;
  if (value > 15) value = 15;
  if (value < -16) value = -16;
  e.score = static_cast<int16_t>(value);
}

void adjust_class_cost(uint8_t cls, int delta) {
  int value = static_cast<int>(class_cost[cls & 63U]) + delta;
  if (value < 0) value = 0;
  if (value > 7) value = 7;
  class_cost[cls & 63U] = static_cast<uint8_t>(value);
}

void add_pending(uint64_t source, uint64_t target, bool prefetch_fill) {
  // Avoid counting repeated fills of the same kind before the target is demanded.
  for (unsigned i = 0; i < PENDING_COUNT; ++i) {
    Pending &p = pending[i];
    if (p.valid && p.source == source && p.target == target &&
        p.prefetch_fill == static_cast<uint8_t>(prefetch_fill) &&
        static_cast<uint32_t>(fill_count - p.fill_stamp) <= PENDING_TTL) {
      p.fill_stamp = fill_count;
      return;
    }
  }
  Pending &p = pending[pending_cursor++ % PENDING_COUNT];
  p.source = source;
  p.target = target;
  p.fill_stamp = fill_count;
  p.prefetch_fill = static_cast<uint8_t>(prefetch_fill);
  p.valid = 1;
}

int find_active(uint64_t target) {
  for (unsigned i = 0; i < ACTIVE_COUNT; ++i)
    if (active[i].valid && active[i].target == target) return static_cast<int>(i);
  return -1;
}

void finish_active(unsigned index, int outcome) {
  // outcome: +1 useful, -1 late/unused, 0 redundant demand or bookkeeping expiry.
  Active &a = active[index];
  if (!a.valid) return;
  if (edge_matches(a.edge_index, a.source, a.target)) {
    Edge &e = edges[a.edge_index];
    if (outcome > 0) adjust_score(e, 3);
    else if (outcome < 0) adjust_score(e, -2);
  }
  if (outcome > 0) adjust_class_cost(a.pc_class, -1);
  else if (outcome < 0) adjust_class_cost(a.pc_class, 2);
  a.valid = 0;
}

void expire_active() {
  for (unsigned i = 0; i < ACTIVE_COUNT; ++i) {
    Active &a = active[i];
    if (a.valid && static_cast<uint32_t>(demand_count - a.demand_stamp) > ACTIVE_TTL)
      finish_active(i, -1);
  }
}

bool recently_requested(uint64_t line) {
  for (unsigned i = 0; i < RECENT_COUNT; ++i) {
    const RecentRequest &r = recent[i];
    if (r.valid && r.line == line &&
        static_cast<uint32_t>(demand_count - r.demand_stamp) <= RECENT_TTL)
      return true;
  }
  return false;
}

void remember_request(uint64_t line) {
  RecentRequest &r = recent[recent_cursor++ % RECENT_COUNT];
  r.line = line;
  r.demand_stamp = demand_count;
  r.valid = 1;
}

void remember_active(uint64_t source, uint64_t target, unsigned index, uint8_t cls) {
  unsigned slot = ACTIVE_COUNT;
  for (unsigned i = 0; i < ACTIVE_COUNT; ++i) {
    if (!active[i].valid) {
      slot = i;
      break;
    }
  }
  if (slot == ACTIVE_COUNT) {
    slot = active_cursor++ % ACTIVE_COUNT;
    finish_active(slot, -1);
  }
  Active &a = active[slot];
  a.source = source;
  a.target = target;
  a.demand_stamp = demand_count;
  a.edge_index = static_cast<uint16_t>(index);
  a.pc_class = cls;
  a.state = 1;
  a.valid = 1;
}

void confirm_target(uint64_t target) {
  for (unsigned i = 0; i < PENDING_COUNT; ++i) {
    Pending &p = pending[i];
    if (!p.valid) continue;
    if (static_cast<uint32_t>(fill_count - p.fill_stamp) > PENDING_TTL) {
      p.valid = 0;
      continue;
    }
    if (p.target != target) continue;

    Edge &e = get_edge(p.source, p.target);
    if (e.support < 15) ++e.support;
    uint8_t &kind_support = p.prefetch_fill ? e.prefetch_fill_support : e.demand_fill_support;
    if (kind_support < 15) ++kind_support;
    // Repeated demand-confirmed fill order is positive evidence; actual
    // prefetch outcomes below can strengthen or weaken this score.
    adjust_score(e, 1);
    p.valid = 0;
  }
}

uint8_t pc_class(uint64_t ip) {
  return static_cast<uint8_t>(fold64(ip) & 63U);
}
}

void pf_init() {
  memset(nodes, 0, sizeof(nodes));
  memset(edges, 0, sizeof(edges));
  memset(pending, 0, sizeof(pending));
  memset(active, 0, sizeof(active));
  memset(fill_history, 0, sizeof(fill_history));
  memset(recent, 0, sizeof(recent));
  memset(class_cost, 0, sizeof(class_cost));
  demand_count = 0;
  fill_count = 0;
  history_cursor = 0;
  pending_cursor = 0;
  active_cursor = 0;
  recent_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++demand_count;
  expire_active();
  const uint64_t line = addr >> 6;

  // Attribute a demand to an issued request before this access can launch more.
  const int active_index = find_active(line);
  if (active_index >= 0) {
    Active &a = active[static_cast<unsigned>(active_index)];
    if (useful_prefetch && a.state == 2)
      finish_active(static_cast<unsigned>(active_index), 1);
    else if (a.state == 1 && !cache_hit)
      finish_active(static_cast<unsigned>(active_index), -1);
    else
      finish_active(static_cast<unsigned>(active_index), 0);
  }

  record_demand(line);
  confirm_target(line);

  const uint8_t cls = pc_class(ip);
  const int threshold = 1 + static_cast<int>(class_cost[cls] / 2);
  int issued = 0;
  bool tried[EDGE_COUNT] = {};

  // The queried source is the current demanded line. Select the strongest
  // eligible convergent successors, without a stride or page-local fallback.
  for (int attempt = 0; attempt < MAX_ISSUES_PER_LOAD; ++attempt) {
    int best = -1;
    int best_rank = -1;
    for (unsigned i = 0; i < EDGE_COUNT; ++i) {
      const Edge &e = edges[i];
      if (tried[i] || !e.valid || e.source != line || e.target == line) continue;
      if (e.support < EDGE_MIN_SUPPORT || e.score < threshold) continue;
      if (recently_requested(e.target) || find_active(e.target) >= 0) continue;
      const int rank = static_cast<int>(e.score) * 16 + static_cast<int>(e.support);
      if (rank > best_rank) {
        best = static_cast<int>(i);
        best_rank = rank;
      }
    }
    if (best < 0) break;
    tried[static_cast<unsigned>(best)] = true;
    const Edge &e = edges[static_cast<unsigned>(best)];
    if (prefetch_line(e.target << 6, 1) == 0) continue;
    remember_request(e.target);
    remember_active(e.source, e.target, static_cast<unsigned>(best), cls);
    ++issued;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  ++fill_count;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int victim = find_active(evicted_line);
    if (victim >= 0 && active[static_cast<unsigned>(victim)].state == 2)
      finish_active(static_cast<unsigned>(victim), -1);
  }

  const uint64_t target = addr >> 6;
  if (prefetch) {
    const int request = find_active(target);
    if (request >= 0 && active[static_cast<unsigned>(request)].state == 1)
      active[static_cast<unsigned>(request)].state = 2;
  }

  // A fill can sponsor edges only from recently filled lines that were already
  // demand-observed. Prefetch fills are tagged separately and cannot recursively
  // train a source until that source itself has been demanded.
  for (unsigned i = 0; i < HISTORY_COUNT; ++i) {
    const FillHistory &h = fill_history[i];
    if (!h.valid || h.line == target ||
        static_cast<uint32_t>(fill_count - h.stamp) > FILL_WINDOW)
      continue;
    Node *source_node = find_node(h.line);
    if (source_node && source_node->demanded)
      add_pending(h.line, target, prefetch != 0);
  }

  FillHistory &entry = fill_history[history_cursor++ % HISTORY_COUNT];
  entry.line = target;
  entry.stamp = fill_count;
  entry.valid = 1;
}