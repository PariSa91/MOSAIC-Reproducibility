#include "pf_api.h"

namespace {
static const int CONTEXT_ENTRIES = 512;
static const int TARGET_ENTRIES = 1024;
static const int LINE_META_ENTRIES = 1024;
static const int MAX_LOOKAHEAD = 32;
static const int MAX_ISSUES_PER_LOAD = 2;
static const int MIN_STABLE_CONFIDENCE = 4;

struct ContextEntry {
  uint64_t first_pc;
  uint64_t second_pc;
  uint64_t successor[2];
  uint8_t count[2];
  bool valid;
};

struct TargetEntry {
  uint64_t pc;
  uint64_t line;
  uint8_t stability;
  uint8_t reputation;
  bool valid;
};

struct LineMeta {
  uint64_t line;
  uint64_t issue_tick;
  uint64_t fill_tick;
  uint64_t target_pc;
  uint8_t state; // 1: issued, 2: filled and awaiting use/eviction
  bool used;
  bool valid;
};

ContextEntry contexts[CONTEXT_ENTRIES];
TargetEntry targets[TARGET_ENTRIES];
LineMeta line_meta[LINE_META_ENTRIES];
uint64_t cache_lines[64][12];
bool cache_valid[64][12];
bool have_pc_history;
uint64_t older_pc, recent_pc;
uint64_t load_tick;
int delay_q8;

uint64_t hash_pair(uint64_t a, uint64_t b) {
  uint64_t x = a ^ (b + 0x9e3779b97f4a7c15ULL + (a << 6) + (a >> 2));
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

ContextEntry *find_context(uint64_t a, uint64_t b) {
  ContextEntry &e = contexts[hash_pair(a, b) % CONTEXT_ENTRIES];
  return e.valid && e.first_pc == a && e.second_pc == b ? &e : nullptr;
}

ContextEntry &get_context(uint64_t a, uint64_t b) {
  ContextEntry &e = contexts[hash_pair(a, b) % CONTEXT_ENTRIES];
  if (!e.valid || e.first_pc != a || e.second_pc != b) {
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.first_pc = a;
    e.second_pc = b;
  }
  return e;
}

void train_context(uint64_t a, uint64_t b, uint64_t successor) {
  ContextEntry &e = get_context(a, b);
  for (int i = 0; i < 2; ++i) {
    if (e.count[i] && e.successor[i] == successor) {
      if (e.count[i] < 7) ++e.count[i];
      return;
    }
  }
  int slot;
  if (e.count[0] == 0) slot = 0;
  else if (e.count[1] == 0) slot = 1;
  else slot = e.count[0] <= e.count[1] ? 0 : 1;
  e.successor[slot] = successor;
  e.count[slot] = 1;
}

TargetEntry *find_target(uint64_t pc) {
  TargetEntry &e = targets[hash_pair(pc, pc ^ 0xa5a5a5a5ULL) % TARGET_ENTRIES];
  return e.valid && e.pc == pc ? &e : nullptr;
}

TargetEntry &observe_target(uint64_t pc, uint64_t line) {
  TargetEntry &e = targets[hash_pair(pc, pc ^ 0xa5a5a5a5ULL) % TARGET_ENTRIES];
  if (!e.valid || e.pc != pc) {
    memset(&e, 0, sizeof(e));
    e.valid = true;
    e.pc = pc;
    e.line = line;
    e.stability = 1;
    e.reputation = 3;
  } else if (e.line == line) {
    if (e.stability < 7) ++e.stability;
  } else {
    e.stability = e.stability > 2 ? static_cast<uint8_t>(e.stability - 2) : 1;
    e.line = line;
  }
  return e;
}

LineMeta *find_line_meta(uint64_t line) {
  LineMeta &m = line_meta[hash_pair(line, line ^ 0x6a09e667f3bcc909ULL) % LINE_META_ENTRIES];
  return m.valid && m.line == line ? &m : nullptr;
}

LineMeta &get_line_meta(uint64_t line) {
  LineMeta &m = line_meta[hash_pair(line, line ^ 0x6a09e667f3bcc909ULL) % LINE_META_ENTRIES];
  if (!m.valid || m.line != line) {
    memset(&m, 0, sizeof(m));
    m.valid = true;
    m.line = line;
  }
  return m;
}

bool in_shadow_l1(uint64_t line) {
  int set = static_cast<int>(line & 63ULL);
  for (int way = 0; way < 12; ++way)
    if (cache_valid[set][way] && cache_lines[set][way] == line) return true;
  return false;
}

void adjust_reputation(uint64_t pc, bool useful) {
  if (pc == 0) return;
  TargetEntry *e = find_target(pc);
  if (!e) return;
  if (useful) {
    if (e->reputation < 7) ++e->reputation;
  } else if (e->reputation > 0) {
    --e->reputation;
  }
}

void evict_line_meta(uint64_t line) {
  LineMeta *m = find_line_meta(line);
  if (!m) return;
  if (m->state == 2 && !m->used) adjust_reputation(m->target_pc, false);
  m->valid = false;
}

int lookahead_horizon() {
  int h = (delay_q8 + 7) / 8;
  if (h < 1) h = 1;
  if (h > MAX_LOOKAHEAD) h = MAX_LOOKAHEAD;
  return h;
}

bool already_attempted(const uint64_t *lines, int count, uint64_t line) {
  for (int i = 0; i < count; ++i)
    if (lines[i] == line) return true;
  return false;
}

void consider_target(uint64_t pc, int distance, uint64_t *attempted,
                     int &attempted_count, int &issued) {
  if (issued >= MAX_ISSUES_PER_LOAD || distance < lookahead_horizon()) return;
  TargetEntry *t = find_target(pc);
  if (!t || t->stability < MIN_STABLE_CONFIDENCE || t->reputation == 0) return;
  uint64_t line = t->line;
  if (in_shadow_l1(line) || already_attempted(attempted, attempted_count, line)) return;

  LineMeta *old = find_line_meta(line);
  if (old) {
    if (old->state == 2) return;
    if (old->state == 1 && load_tick - old->issue_tick < 256) return;
    old->valid = false;
  }
  if (attempted_count < 4) attempted[attempted_count++] = line;
  if (prefetch_line(line << 6, 1) != 0) {
    LineMeta &m = get_line_meta(line);
    m.issue_tick = load_tick;
    m.fill_tick = 0;
    m.target_pc = pc;
    m.state = 1;
    m.used = false;
    ++issued;
  }
}

void follow_context(uint64_t a, uint64_t b) {
  uint64_t attempted[4];
  int attempted_count = 0;
  int issued = 0;
  uint64_t path_a = a, path_b = b;

  for (int distance = 1; distance <= MAX_LOOKAHEAD; ++distance) {
    ContextEntry *e = find_context(path_a, path_b);
    if (!e) break;
    int best = -1;
    if (e->count[0] >= 2) best = 0;
    if (e->count[1] >= 2 && (best < 0 || e->count[1] > e->count[best])) best = 1;
    if (best < 0) break;

    uint64_t next_pc = e->successor[best];
    // The alternate successor is considered at this same predicted load-event distance.
    int other = 1 - best;
    if (e->count[other] >= 3 && e->count[other] + 1 >= e->count[best])
      consider_target(e->successor[other], distance, attempted, attempted_count, issued);
    consider_target(next_pc, distance, attempted, attempted_count, issued);
    if (issued >= MAX_ISSUES_PER_LOAD) break;
    path_a = path_b;
    path_b = next_pc;
  }
}
} // namespace

void pf_init() {
  memset(contexts, 0, sizeof(contexts));
  memset(targets, 0, sizeof(targets));
  memset(line_meta, 0, sizeof(line_meta));
  memset(cache_lines, 0, sizeof(cache_lines));
  memset(cache_valid, 0, sizeof(cache_valid));
  have_pc_history = false;
  older_pc = recent_pc = 0;
  load_tick = 0;
  delay_q8 = 16; // Start with a two-load-event horizon; fills refine it online.
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++load_tick;
  uint64_t line = addr >> 6;

  if (useful_prefetch) {
    LineMeta *m = find_line_meta(line);
    if (m && m->state == 2 && !m->used) {
      m->used = true;
      adjust_reputation(m->target_pc, true);
    }
  }

  observe_target(ip, line);
  if (have_pc_history) train_context(older_pc, recent_pc, ip);

  if (have_pc_history) follow_context(recent_pc, ip);
  if (!have_pc_history) {
    recent_pc = ip;
    have_pc_history = true;
  } else {
    older_pc = recent_pc;
    recent_pc = ip;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)evicted_addr;
  uint64_t line = addr >> 6;
  if (set < 0 || set >= 64 || way < 0 || way >= 12) return;

  if (cache_valid[set][way]) {
    uint64_t old_line = cache_lines[set][way];
    if (old_line != line) evict_line_meta(old_line);
  }
  cache_lines[set][way] = line;
  cache_valid[set][way] = true;

  LineMeta *m = find_line_meta(line);
  if (prefetch) {
    if (!m) m = &get_line_meta(line);
    if (m->state == 1) {
      uint64_t elapsed = load_tick >= m->issue_tick ? load_tick - m->issue_tick : 1;
      if (elapsed < 1) elapsed = 1;
      if (elapsed > static_cast<uint64_t>(MAX_LOOKAHEAD * 2)) elapsed = MAX_LOOKAHEAD * 2;
      int observed_q8 = static_cast<int>(elapsed * 8);
      delay_q8 = (7 * delay_q8 + observed_q8) / 8;
      if (delay_q8 < 8) delay_q8 = 8;
      if (delay_q8 > MAX_LOOKAHEAD * 8) delay_q8 = MAX_LOOKAHEAD * 8;
    } else {
      m->issue_tick = load_tick;
      m->target_pc = 0;
    }
    m->fill_tick = load_tick;
    m->state = 2;
    m->used = false;
  } else if (m && m->state == 1) {
    m->state = 0;
    m->valid = false;
  }
}