#include "pf_api.h"

#define SURVIVAL_MARGIN 2

namespace {
constexpr unsigned PC_ENTRIES = 256;
constexpr unsigned EDGE_ENTRIES = 512;
constexpr unsigned TRACK_ENTRIES = 128;
constexpr unsigned HIST_BINS = 4;

struct Feedback {
  uint8_t used[HIST_BINS];
  uint8_t failed[HIST_BINS];
  uint8_t late;
};

struct PcState {
  uint64_t tag;
  uint64_t last_line;
  Feedback cls[3];
  uint8_t valid;
  uint8_t last_valid;
};

struct Edge {
  uint64_t key;
  uint64_t target;
  uint8_t confidence;
  uint8_t valid;
};

struct Tracked {
  uint64_t line;
  uint64_t pc;
  uint32_t issue_tick;
  uint32_t fill_base;
  uint8_t pressure_class;
  uint8_t state; // 0: request pending, 1: filled in L1
  uint8_t valid;
};

PcState pcs[PC_ENTRIES];
Edge edges[EDGE_ENTRIES];
Tracked tracked[TRACK_ENTRIES];
uint32_t set_fills[64];
uint8_t set_pressure[64];
uint32_t load_tick;
uint32_t total_fills;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

unsigned pc_index(uint64_t ip) {
  return static_cast<unsigned>(mix64(ip) & (PC_ENTRIES - 1));
}

unsigned pressure_class(unsigned set) {
  const unsigned p = set_pressure[set & 63];
  return p < 3 ? 0 : (p < 8 ? 1 : 2);
}

unsigned gap_bin(uint32_t gap) {
  if (gap <= 1) return 0;
  if (gap <= 3) return 1;
  if (gap <= 7) return 2;
  return 3;
}

void sat_inc(uint8_t& v) {
  if (v != 255) ++v;
}

void record_outcome(uint64_t ip, unsigned cls, bool used, uint32_t gap, bool late) {
  PcState& p = pcs[pc_index(ip)];
  if (!p.valid || p.tag != ip) return;
  Feedback& f = p.cls[cls < 3 ? cls : 0];
  if (used) {
    sat_inc(f.used[gap_bin(gap)]);
  } else {
    sat_inc(f.failed[gap_bin(gap)]);
    if (late) sat_inc(f.late);
  }
}

unsigned hist_sum(const uint8_t* h) {
  unsigned n = 0;
  for (unsigned i = 0; i < HIST_BINS; ++i) n += h[i];
  return n;
}

unsigned use_median(const Feedback& f) {
  const unsigned total = hist_sum(f.used);
  if (!total) return 0;
  const unsigned wanted = (total + 1) / 2;
  unsigned seen = 0;
  const unsigned upper[HIST_BINS] = {1, 3, 7, 15};
  for (unsigned i = 0; i < HIST_BINS; ++i) {
    seen += f.used[i];
    if (seen >= wanted) return upper[i];
  }
  return 15;
}

unsigned survival_window(const Feedback& f) {
  unsigned all[HIST_BINS];
  unsigned total = 0;
  for (unsigned i = 0; i < HIST_BINS; ++i) {
    all[i] = static_cast<unsigned>(f.used[i]) + f.failed[i];
    total += all[i];
  }
  if (!total) return 0;
  const unsigned wanted = (3 * total + 3) / 4;
  const unsigned upper[HIST_BINS] = {1, 3, 7, 15};
  unsigned seen = 0;
  for (unsigned i = 0; i < HIST_BINS; ++i) {
    seen += all[i];
    if (seen >= wanted) return upper[i];
  }
  return 15;
}

uint64_t edge_key(uint64_t ip, uint64_t source_line) {
  return mix64(ip ^ mix64(source_line + 0x9e3779b97f4a7c15ULL));
}

bool lookup_target(uint64_t ip, uint64_t source_line, uint64_t& target) {
  const uint64_t key = edge_key(ip, source_line);
  const Edge& e = edges[key & (EDGE_ENTRIES - 1)];
  if (!e.valid || e.key != key || e.confidence < 2) return false;
  target = e.target;
  return true;
}

void train_edge(uint64_t ip, uint64_t source_line, uint64_t target_line) {
  if (source_line == target_line) return;
  const uint64_t key = edge_key(ip, source_line);
  Edge& e = edges[key & (EDGE_ENTRIES - 1)];
  if (e.valid && e.key == key && e.target == target_line) {
    if (e.confidence < 7) ++e.confidence;
  } else {
    e.key = key;
    e.target = target_line;
    e.confidence = 1;
    e.valid = 1;
  }
}

int find_tracked(uint64_t line) {
  for (unsigned i = 0; i < TRACK_ENTRIES; ++i)
    if (tracked[i].valid && tracked[i].line == line) return static_cast<int>(i);
  return -1;
}

int reserve_tracking_slot() {
  int oldest = -1;
  uint32_t oldest_age = 0;
  for (unsigned i = 0; i < TRACK_ENTRIES; ++i) {
    Tracked& t = tracked[i];
    if (!t.valid) return static_cast<int>(i);
    const uint32_t age = load_tick - t.issue_tick;
    if (age > 256) {
      t.valid = 0;
      return static_cast<int>(i);
    }
    if (oldest < 0 || age > oldest_age) {
      oldest = static_cast<int>(i);
      oldest_age = age;
    }
  }
  return -1;
}

bool admission_allowed(const PcState& p, unsigned cls) {
  const Feedback& f = p.cls[cls];
  const unsigned used = hist_sum(f.used);
  unsigned failed = hist_sum(f.failed);
  const unsigned total = used + failed;
  // Limited exploration seeds the survival estimate without turning unknown
  // candidates into an unrestricted stream.
  if (total < 3) return (load_tick & 3u) == 0;
  if (used < 2 || used * 3 < total) return false;
  const unsigned expected_use = use_median(f);
  const unsigned observed_survival = survival_window(f);
  return observed_survival >= expected_use + SURVIVAL_MARGIN;
}
}

void pf_init() {
  memset(pcs, 0, sizeof(pcs));
  memset(edges, 0, sizeof(edges));
  memset(tracked, 0, sizeof(tracked));
  memset(set_fills, 0, sizeof(set_fills));
  memset(set_pressure, 0, sizeof(set_pressure));
  load_tick = 0;
  total_fills = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++load_tick;
  const uint64_t line = addr >> 6;

  const int ti = find_tracked(line);
  if (ti >= 0) {
    Tracked& t = tracked[ti];
    const uint32_t gap = t.state ? (set_fills[line & 63] - t.fill_base) : 0;
    if (useful_prefetch && t.state)
      record_outcome(t.pc, t.pressure_class, true, gap, false);
    else
      record_outcome(t.pc, t.pressure_class, false, gap, true);
    t.valid = 0;
  }

  PcState& p = pcs[pc_index(ip)];
  if (!p.valid || p.tag != ip) {
    memset(&p, 0, sizeof(p));
    p.tag = ip;
    p.valid = 1;
  }

  uint64_t candidate = 0;
  const bool has_candidate = lookup_target(ip, line, candidate);
  const uint64_t current_line = line;
  if (p.last_valid) train_edge(ip, p.last_line, current_line);
  p.last_line = current_line;
  p.last_valid = 1;

  if (has_candidate && candidate != line) {
    const unsigned set = static_cast<unsigned>(candidate & 63);
    const unsigned cls = pressure_class(set);
    bool already_tracked = find_tracked(candidate) >= 0;
    if (!already_tracked && admission_allowed(p, cls)) {
      const int slot = reserve_tracking_slot();
      if (slot >= 0 && prefetch_line(candidate << 6, 1) != 0) {
        Tracked& t = tracked[slot];
        t.line = candidate;
        t.pc = ip;
        t.issue_tick = load_tick;
        t.fill_base = 0;
        t.pressure_class = static_cast<uint8_t>(cls);
        t.state = 0;
        t.valid = 1;
      }
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  const uint64_t line = addr >> 6;
  const unsigned destination_set = static_cast<unsigned>(set) & 63;
  ++set_fills[destination_set];
  if (set_pressure[destination_set] < 15) ++set_pressure[destination_set];
  if ((++total_fills & 255u) == 0) {
    for (unsigned s = 0; s < 64; ++s)
      if (set_pressure[s]) --set_pressure[s];
  }

  const int arriving = find_tracked(line);
  if (prefetch && arriving >= 0) {
    Tracked& t = tracked[arriving];
    t.state = 1;
    t.fill_base = set_fills[destination_set];
  }

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int old = find_tracked(evicted_line);
    if (old >= 0 && tracked[old].state) {
      Tracked& t = tracked[old];
      const uint32_t gap = set_fills[evicted_line & 63] - t.fill_base;
      record_outcome(t.pc, t.pressure_class, false, gap, false);
      t.valid = 0;
    }
  }
}