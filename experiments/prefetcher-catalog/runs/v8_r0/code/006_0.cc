#include "pf_api.h"

namespace {
#define BURST_MAX_EVENTS 12

static const int MODEL_SETS = 32;
static const int MODEL_WAYS = 4;
static const int CANDIDATES = 12;
static const int REPLAY_CANDIDATES = 4;
static const int REQUESTS = 128;
static const int RECENT_DEMANDS = 64;
static const int TARGET_CONFIDENCE = 2;
static const int POST_WINDOW = 24;

struct Candidate {
  int64_t delta;
  uint16_t count;
  uint16_t mean_position;
  uint32_t age;
  bool valid;
};

struct Model {
  uint64_t signature;
  uint32_t age;
  uint16_t occurrences;
  bool valid;
  Candidate candidates[CANDIDATES];
};

struct Request {
  uint64_t line;
  uint64_t issue_event;
  bool valid;
};

struct ReplayItem {
  int64_t delta;
  uint16_t position;
  bool valid;
  bool done;
};

Model models[MODEL_SETS][MODEL_WAYS];
Request requests[REQUESTS];
ReplayItem replay[REPLAY_CANDIDATES];
uint64_t recent_demands[RECENT_DEMANDS];
uint64_t event_number;
uint64_t burst_base;
uint64_t burst_hash;
uint64_t burst_start_event;
uint64_t pending_base;
uint64_t pending_end_event;
uint32_t age_clock;
uint16_t burst_events;
uint8_t burst_hit_run;
int pending_model;
int pending_seen[CANDIDATES];
int pending_seen_count;
int replay_model;
int replay_count;
int replay_base_valid;
int64_t latency_events;
int recent_cursor;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= UINT64_C(0xbf58476d1ce4e5b9);
  x ^= x >> 27;
  x *= UINT64_C(0x94d049bb133111eb);
  x ^= x >> 31;
  return x;
}

int64_t line_delta(uint64_t line, uint64_t base) {
  if (line >= base) return (int64_t)(line - base);
  return -(int64_t)(base - line);
}

bool add_delta(uint64_t base, int64_t delta, uint64_t &result) {
  if (delta >= 0) {
    uint64_t d = (uint64_t)delta;
    if (base > UINT64_MAX - d) return false;
    result = base + d;
  } else {
    uint64_t d = (uint64_t)(-(delta + 1)) + 1;
    if (base < d) return false;
    result = base - d;
  }
  return true;
}

int model_set(uint64_t signature) {
  return (int)(mix64(signature) % MODEL_SETS);
}

int find_model(uint64_t signature, bool allocate) {
  int set = model_set(signature);
  int victim = 0;
  for (int w = 0; w < MODEL_WAYS; ++w) {
    Model &m = models[set][w];
    if (m.valid && m.signature == signature) {
      m.age = ++age_clock;
      return set * MODEL_WAYS + w;
    }
    if (!m.valid) victim = w;
    else if (models[set][victim].valid && m.age < models[set][victim].age) victim = w;
  }
  if (!allocate) return -1;
  Model &m = models[set][victim];
  memset(&m, 0, sizeof(m));
  m.signature = signature;
  m.valid = true;
  m.age = ++age_clock;
  return set * MODEL_WAYS + victim;
}

Model &get_model(int index) {
  return models[index / MODEL_WAYS][index % MODEL_WAYS];
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUESTS; ++i)
    if (requests[i].valid && requests[i].line == line) return i;
  return -1;
}

void remember_request(uint64_t line) {
  int slot = -1;
  for (int i = 0; i < REQUESTS; ++i) {
    if (!requests[i].valid) { slot = i; break; }
    if (slot < 0 || requests[i].issue_event < requests[slot].issue_event) slot = i;
  }
  requests[slot].line = line;
  requests[slot].issue_event = event_number;
  requests[slot].valid = true;
}

bool recently_demanded(uint64_t line) {
  for (int i = 0; i < RECENT_DEMANDS; ++i)
    if (recent_demands[i] == line) return true;
  return false;
}

void remember_demand(uint64_t line) {
  recent_demands[recent_cursor] = line;
  recent_cursor = (recent_cursor + 1) % RECENT_DEMANDS;
}

void train_pending(uint64_t line) {
  if (pending_model < 0 || event_number > pending_end_event) return;
  int64_t delta = line_delta(line, pending_base);
  for (int i = 0; i < pending_seen_count; ++i)
    if (pending_seen[i] == (int)(mix64((uint64_t)delta) & 0x7fffffffU)) return;
  if (pending_seen_count < CANDIDATES)
    pending_seen[pending_seen_count++] = (int)(mix64((uint64_t)delta) & 0x7fffffffU);

  Model &m = get_model(pending_model);
  int slot = -1;
  for (int i = 0; i < CANDIDATES; ++i) {
    if (m.candidates[i].valid && m.candidates[i].delta == delta) { slot = i; break; }
    if (!m.candidates[i].valid && slot < 0) slot = i;
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < CANDIDATES; ++i)
      if (m.candidates[i].count < m.candidates[slot].count ||
          (m.candidates[i].count == m.candidates[slot].count && m.candidates[i].age < m.candidates[slot].age)) slot = i;
    if (m.candidates[slot].count > 1) return;
  }
  Candidate &c = m.candidates[slot];
  uint16_t pos = (uint16_t)(event_number - pending_end_event);
  if (!c.valid || c.delta != delta) {
    memset(&c, 0, sizeof(c));
    c.valid = true;
    c.delta = delta;
    c.count = 1;
    c.mean_position = pos;
  } else {
    if (c.count < 255) {
      c.mean_position = (uint16_t)((uint32_t(c.mean_position) * c.count + pos) / (c.count + 1));
      ++c.count;
    }
  }
  c.age = ++age_clock;
}

void begin_replay(int index, uint64_t base) {
  replay_model = index;
  replay_count = 0;
  replay_base_valid = 1;
  for (int i = 0; i < REPLAY_CANDIDATES; ++i) {
    replay[i].valid = false;
    replay[i].done = true;
  }
  if (index < 0) return;
  Model &m = get_model(index);
  int chosen[REPLAY_CANDIDATES];
  for (int i = 0; i < REPLAY_CANDIDATES; ++i) chosen[i] = -1;
  for (int c = 0; c < CANDIDATES; ++c) {
    Candidate &cand = m.candidates[c];
    if (!cand.valid || cand.count < TARGET_CONFIDENCE || cand.mean_position == 0) continue;
    int insert = -1;
    for (int k = 0; k < REPLAY_CANDIDATES; ++k) {
      if (chosen[k] < 0 || cand.count > m.candidates[chosen[k]].count) { insert = k; break; }
    }
    if (insert >= 0) {
      for (int k = REPLAY_CANDIDATES - 1; k > insert; --k) chosen[k] = chosen[k - 1];
      chosen[insert] = c;
    }
  }
  for (int k = 0; k < REPLAY_CANDIDATES; ++k) {
    if (chosen[k] < 0) continue;
    Candidate &cand = m.candidates[chosen[k]];
    replay[replay_count].delta = cand.delta;
    replay[replay_count].position = cand.mean_position;
    replay[replay_count].valid = true;
    replay[replay_count].done = false;
    ++replay_count;
  }
  (void)base;
}

void issue_replay(uint64_t base, uint64_t current_line) {
  if (!replay_base_valid) return;
  for (int i = 0; i < replay_count; ++i) {
    ReplayItem &r = replay[i];
    if (!r.valid || r.done) continue;
    uint64_t target;
    if (!add_delta(base, r.delta, target)) { r.done = true; continue; }
    if (target == current_line || recently_demanded(target)) { r.done = true; continue; }
    uint64_t elapsed = event_number - pending_end_event;
    if (elapsed >= r.position) { r.done = true; continue; }
    uint64_t remaining = r.position - elapsed;
    if ((int64_t)remaining > latency_events) continue;
    if (find_request(target) >= 0) { r.done = true; continue; }
    if (prefetch_line(target << 6, 1)) {
      remember_request(target);
      r.done = true;
    }
  }
}

void close_burst() {
  uint64_t signature = mix64(burst_hash ^ (uint64_t(burst_events) << 48));
  int idx = find_model(signature, true);
  Model &m = get_model(idx);
  if (m.occurrences < 65535) ++m.occurrences;
  pending_model = idx;
  pending_base = burst_base;
  pending_end_event = event_number;
  pending_seen_count = 0;
  begin_replay(idx, burst_base);
  burst_events = 0;
  burst_hit_run = 0;
  burst_hash = 0;
}

void add_burst_event(uint64_t line, int cache_hit) {
  if (burst_events == 0) {
    burst_base = line;
    burst_start_event = event_number;
    burst_hash = UINT64_C(0x6a09e667f3bcc909);
  }
  int64_t d = line_delta(line, burst_base);
  uint64_t token = mix64((uint64_t)d ^ (cache_hit ? UINT64_C(0xa5a5a5a5) : UINT64_C(0x5a5a5a5a)));
  burst_hash = mix64(burst_hash ^ token ^ (uint64_t(burst_events + 1) * UINT64_C(0x9e3779b97f4a7c15)));
  if (burst_events < 65535) ++burst_events;
  if (cache_hit) { if (burst_hit_run < 255) ++burst_hit_run; }
  else burst_hit_run = 0;
}
} // namespace

void pf_init() {
  memset(models, 0, sizeof(models));
  memset(requests, 0, sizeof(requests));
  memset(replay, 0, sizeof(replay));
  memset(recent_demands, 0, sizeof(recent_demands));
  event_number = 0;
  burst_base = burst_hash = burst_start_event = 0;
  pending_base = pending_end_event = 0;
  age_clock = 0;
  burst_events = burst_hit_run = 0;
  pending_model = -1;
  pending_seen_count = 0;
  replay_model = -1;
  replay_count = replay_base_valid = 0;
  latency_events = 4;
  recent_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)useful_prefetch;
  (void)type;
  ++event_number;
  uint64_t line = addr >> 6;

  int req = find_request(line);
  if (req >= 0) {
    uint64_t elapsed = event_number - requests[req].issue_event;
    if (elapsed > (uint64_t)latency_events && latency_events < 16) latency_events = (int64_t)elapsed;
    requests[req].valid = false;
  }
  remember_demand(line);
  train_pending(line);

  if (burst_events != 0) issue_replay(burst_base, line);
  add_burst_event(line, cache_hit != 0);
  if (burst_hit_run >= 3 || burst_events >= BURST_MAX_EVENTS) close_burst();
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)evicted_addr;
  if (!prefetch) return;
  uint64_t line = addr >> 6;
  int req = find_request(line);
  if (req < 0) return;
  uint64_t sample = event_number - requests[req].issue_event;
  if (sample < 1) sample = 1;
  if (sample > 16) sample = 16;
  latency_events = (3 * latency_events + (int64_t)sample) / 4;
  if (latency_events < 1) latency_events = 1;
  if (latency_events > 16) latency_events = 16;
  requests[req].valid = false;
}