#include "pf_api.h"

#define PHASE_WINDOW_LOADS 1024
#define PHASE_CONF_MIN 2
#define PHASE_LEAD_LOADS 192

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int NUM_PHASES = 16;
constexpr int PHASE_PAGES = 8;
constexpr int CURRENT_PAGES = 8;
constexpr int TRACK_ENTRIES = 128;
constexpr int WINDOW_BUDGET = 96;

struct FootprintPage {
  uint64_t tag;
  uint8_t support[64];
  uint8_t position[64];
  uint8_t valid;
};

struct Phase {
  uint8_t signature[NUM_SETS];
  FootprintPage pages[PHASE_PAGES];
  uint32_t last_used;
  uint16_t generation;
  uint8_t valid;
};

struct CurrentPage {
  uint64_t tag;
  uint64_t bitmap;
  uint16_t first_position[64];
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t generation;
  uint8_t phase;
  uint8_t page;
  uint8_t offset;
  uint8_t valid;
  uint8_t arrived;
  uint8_t demanded;
  uint8_t penalized;
};

Phase phases[NUM_PHASES];
CurrentPage current_pages[CURRENT_PAGES];
TrackEntry tracked[TRACK_ENTRIES];
uint64_t resident_lines[NUM_SETS][NUM_WAYS];
uint16_t resident_valid[NUM_SETS];
uint16_t set_loads[NUM_SETS];
uint16_t set_misses[NUM_SETS];
uint8_t window_signature[NUM_SETS];
uint32_t phase_clock;
uint32_t window_position;
uint32_t window_requests;
int active_phase;
uint64_t issued[PHASE_PAGES];

int find_current_page(uint64_t tag) {
  for (int i = 0; i < CURRENT_PAGES; ++i)
    if (current_pages[i].valid && current_pages[i].tag == tag) return i;
  return -1;
}

int find_phase_page(int phase, uint64_t tag) {
  if (phase < 0 || phase >= NUM_PHASES || !phases[phase].valid) return -1;
  for (int i = 0; i < PHASE_PAGES; ++i)
    if (phases[phase].pages[i].valid && phases[phase].pages[i].tag == tag) return i;
  return -1;
}

int find_track(uint64_t line) {
  for (int i = 0; i < TRACK_ENTRIES; ++i)
    if (tracked[i].valid && tracked[i].line == line) return i;
  return -1;
}

int allocate_track(uint64_t line, int phase, int page, int offset) {
  int slot = -1;
  for (int i = 0; i < TRACK_ENTRIES; ++i) {
    if (!tracked[i].valid) { slot = i; break; }
  }
  if (slot < 0) {
    slot = static_cast<int>(line % TRACK_ENTRIES);
  }
  TrackEntry &t = tracked[slot];
  t.line = line;
  t.phase = static_cast<uint8_t>(phase);
  t.page = static_cast<uint8_t>(page);
  t.offset = static_cast<uint8_t>(offset);
  t.generation = phases[phase].generation;
  t.valid = 1;
  t.arrived = 0;
  t.demanded = 0;
  t.penalized = 0;
  return slot;
}

void reduce_support(const TrackEntry &t) {
  if (t.phase >= NUM_PHASES) return;
  Phase &p = phases[t.phase];
  if (!p.valid || p.generation != t.generation || t.page >= PHASE_PAGES) return;
  FootprintPage &fp = p.pages[t.page];
  if (fp.valid && t.offset < 64 && fp.support[t.offset] > 0)
    --fp.support[t.offset];
}

int line_is_resident(uint64_t line) {
  const int set = static_cast<int>(line & 63ULL);
  const uint16_t mask = resident_valid[set];
  for (int way = 0; way < NUM_WAYS; ++way)
    if ((mask & (1U << way)) && resident_lines[set][way] == line) return 1;
  return 0;
}

void build_signature(uint8_t out[NUM_SETS]) {
  for (int s = 0; s < NUM_SETS; ++s) {
    const unsigned n = set_loads[s];
    if (n == 0) { out[s] = 0; continue; }
    const unsigned activity = n <= 1 ? 1 : (n <= 4 ? 2 : 3);
    unsigned miss_bin = (static_cast<unsigned>(set_misses[s]) * 4U) / n;
    if (miss_bin > 3) miss_bin = 3;
    out[s] = static_cast<uint8_t>((activity << 2) | miss_bin);
  }
}

int signature_distance(const uint8_t a[NUM_SETS], const uint8_t b[NUM_SETS]) {
  int distance = 0;
  for (int s = 0; s < NUM_SETS; ++s) {
    if (a[s] == 0 || b[s] == 0) {
      if (a[s] != b[s]) distance += 3;
    } else {
      const int aa = a[s] >> 2, ba = b[s] >> 2;
      const int am = a[s] & 3, bm = b[s] & 3;
      distance += (aa > ba ? aa - ba : ba - aa);
      distance += 2 * (am > bm ? am - bm : bm - am);
    }
  }
  return distance;
}

int select_phase(const uint8_t sig[NUM_SETS]) {
  int best = -1;
  int best_distance = 1000000;
  for (int i = 0; i < NUM_PHASES; ++i) {
    if (!phases[i].valid) continue;
    const int d = signature_distance(sig, phases[i].signature);
    if (d < best_distance) { best_distance = d; best = i; }
  }
  // Allow modest per-window variation while avoiding unrelated phase merges.
  if (best >= 0 && best_distance <= 20) return best;
  for (int i = 0; i < NUM_PHASES; ++i)
    if (!phases[i].valid) return i;
  int oldest = 0;
  for (int i = 1; i < NUM_PHASES; ++i)
    if (phases[i].last_used < phases[oldest].last_used) oldest = i;
  return oldest;
}

int find_or_add_footprint_page(int phase, uint64_t tag) {
  int slot = find_phase_page(phase, tag);
  if (slot >= 0) return slot;
  int empty = -1;
  for (int i = 0; i < PHASE_PAGES; ++i) {
    if (!phases[phase].pages[i].valid) { empty = i; break; }
  }
  if (empty < 0) {
    unsigned lowest = 0xffffffffU;
    for (int i = 0; i < PHASE_PAGES; ++i) {
      unsigned sum = 0;
      for (int o = 0; o < 64; ++o) sum += phases[phase].pages[i].support[o];
      if (sum < lowest) { lowest = sum; empty = i; }
    }
  }
  FootprintPage &fp = phases[phase].pages[empty];
  memset(&fp, 0, sizeof(fp));
  fp.tag = tag;
  fp.valid = 1;
  return empty;
}

void train_phase(int phase) {
  for (int c = 0; c < CURRENT_PAGES; ++c) {
    const CurrentPage &cp = current_pages[c];
    if (!cp.valid) continue;
    const int slot = find_or_add_footprint_page(phase, cp.tag);
    FootprintPage &fp = phases[phase].pages[slot];
    uint64_t bits = cp.bitmap;
    while (bits) {
      const int off = __builtin_ctzll(bits);
      bits &= bits - 1;
      const uint8_t qpos = static_cast<uint8_t>((static_cast<uint32_t>(cp.first_position[off]) * 255U) /
                                                static_cast<uint32_t>(PHASE_WINDOW_LOADS));
      uint8_t &count = fp.support[off];
      if (count < 7) {
        const unsigned old_count = count;
        fp.position[off] = static_cast<uint8_t>((static_cast<unsigned>(fp.position[off]) * old_count + qpos) /
                                                 (old_count + 1));
        ++count;
      } else {
        fp.position[off] = static_cast<uint8_t>((static_cast<unsigned>(fp.position[off]) * 7U + qpos) / 8U);
      }
    }
  }
}

void reset_window() {
  memset(current_pages, 0, sizeof(current_pages));
  memset(set_loads, 0, sizeof(set_loads));
  memset(set_misses, 0, sizeof(set_misses));
  memset(issued, 0, sizeof(issued));
  window_position = 0;
  window_requests = 0;
}

void finish_window() {
  build_signature(window_signature);
  int chosen = select_phase(window_signature);
  if (!phases[chosen].valid || signature_distance(window_signature, phases[chosen].signature) > 20) {
    memset(&phases[chosen], 0, sizeof(phases[chosen]));
    ++phases[chosen].generation;
    if (phases[chosen].generation == 0) phases[chosen].generation = 1;
    memcpy(phases[chosen].signature, window_signature, sizeof(window_signature));
    phases[chosen].valid = 1;
  }
  train_phase(chosen);
  phases[chosen].last_used = ++phase_clock;
  active_phase = chosen;
  reset_window();
}

void remember_demand(uint64_t line, uint32_t position) {
  const uint64_t page_tag = line >> 6;
  int slot = find_current_page(page_tag);
  if (slot < 0) {
    for (int i = 0; i < CURRENT_PAGES; ++i) {
      if (!current_pages[i].valid) { slot = i; break; }
    }
  }
  if (slot < 0) return;
  CurrentPage &cp = current_pages[slot];
  if (!cp.valid) {
    memset(&cp, 0, sizeof(cp));
    cp.valid = 1;
    cp.tag = page_tag;
  }
  const unsigned off = static_cast<unsigned>(line & 63ULL);
  const uint64_t mask = 1ULL << off;
  if ((cp.bitmap & mask) == 0) {
    cp.bitmap |= mask;
    cp.first_position[off] = static_cast<uint16_t>(position);
  }
}

void issue_from_active_phase() {
  if (active_phase < 0 || active_phase >= NUM_PHASES || !phases[active_phase].valid ||
      window_requests >= WINDOW_BUDGET) return;
  int best_page = -1, best_offset = -1;
  int best_score = -1;
  const int pos = static_cast<int>(window_position);
  for (int p = 0; p < PHASE_PAGES; ++p) {
    FootprintPage &fp = phases[active_phase].pages[p];
    if (!fp.valid) continue;
    for (int o = 0; o < 64; ++o) {
      const int confidence = fp.support[o];
      if (confidence < PHASE_CONF_MIN || (issued[p] & (1ULL << o))) continue;
      const int target = (static_cast<int>(fp.position[o]) * PHASE_WINDOW_LOADS) / 255;
      const int ahead = target - pos;
      if (ahead <= 0 || ahead > PHASE_LEAD_LOADS) continue;
      const uint64_t line = (fp.tag << 6) | static_cast<uint64_t>(o);
      const int cpage = find_current_page(fp.tag);
      if (cpage >= 0 && (current_pages[cpage].bitmap & (1ULL << o))) continue;
      if (line_is_resident(line) || find_track(line) >= 0) continue;
      const int score = confidence * 512 + ahead;
      if (score > best_score) {
        best_score = score;
        best_page = p;
        best_offset = o;
      }
    }
  }
  if (best_page < 0) return;
  FootprintPage &fp = phases[active_phase].pages[best_page];
  const uint64_t line = (fp.tag << 6) | static_cast<uint64_t>(best_offset);
  const int set = static_cast<int>(line & 63ULL);
  const bool high_pressure = set_misses[set] >= 8;
  const int fill_l1 = (fp.support[best_offset] >= 4 && !high_pressure) ? 1 : 0;
  if (prefetch_line(line << 6, fill_l1) != 0) {
    issued[best_page] |= (1ULL << best_offset);
    ++window_requests;
    allocate_track(line, active_phase, best_page, best_offset);
  }
}
}

void pf_init() {
  memset(phases, 0, sizeof(phases));
  memset(current_pages, 0, sizeof(current_pages));
  memset(tracked, 0, sizeof(tracked));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(set_loads, 0, sizeof(set_loads));
  memset(set_misses, 0, sizeof(set_misses));
  memset(window_signature, 0, sizeof(window_signature));
  memset(issued, 0, sizeof(issued));
  phase_clock = 0;
  window_position = 0;
  window_requests = 0;
  active_phase = -1;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & 63ULL);
  if (set_loads[set] != 0xffffU) ++set_loads[set];
  if (!cache_hit && set_misses[set] != 0xffffU) ++set_misses[set];

  const int ti = find_track(line);
  if (ti >= 0) {
    TrackEntry &t = tracked[ti];
    if (useful_prefetch) {
      t.demanded = 1;
    } else if (!t.arrived && !t.penalized) {
      reduce_support(t);
      t.penalized = 1;
    }
  }

  remember_demand(line, window_position);
  issue_from_active_phase();

  ++window_position;
  if (window_position >= PHASE_WINDOW_LOADS) finish_window();
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS) return;
  if (resident_valid[set] & (1U << way)) {
    const uint64_t old_line = resident_lines[set][way];
    if (old_line == (evicted_addr >> 6) && evicted_addr != 0) {
      const int ti = find_track(old_line);
      if (ti >= 0) {
        TrackEntry &t = tracked[ti];
        if (t.arrived && !t.demanded) reduce_support(t);
        t.valid = 0;
      }
    }
  }
  const uint64_t line = addr >> 6;
  resident_lines[set][way] = line;
  resident_valid[set] |= static_cast<uint16_t>(1U << way);
  if (prefetch) {
    const int ti = find_track(line);
    if (ti >= 0) {
      tracked[ti].arrived = 1;
      if (tracked[ti].penalized) tracked[ti].valid = 0;
    }
  }
}