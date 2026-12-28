#include "pf_api.h"

namespace {
static const int SETS = 64;
static const int WAYS = 12;
static const int MODEL_ENTRIES = 128;
static const int TARGETS_PER_MODEL = 4;
static const int REQUEST_ENTRIES = 256;
static const int MAX_EPISODES = 48;
static const int MIN_BUNDLE_SUPPORT = 2;

struct Target {
  uint64_t line;
  uint8_t good;
  uint8_t bad;
  bool valid;
};

struct Model {
  uint16_t key;
  uint16_t generation;
  bool valid;
  Target targets[TARGETS_PER_MODEL];
};

struct Slot {
  uint64_t line;
  uint16_t model_generation;
  uint8_t model_index;
  uint8_t target_index;
  int8_t episode;
  bool valid;
  bool prefetched;
  bool used;
};

struct Request {
  uint64_t line;
  uint16_t model_generation;
  uint8_t model_index;
  uint8_t target_index;
  bool valid;
};

struct Episode {
  uint64_t anchor_line;
  uint16_t key;
  uint64_t targets[TARGETS_PER_MODEL];
  uint8_t count;
  uint64_t age;
  bool valid;
};

Model models[MODEL_ENTRIES];
Slot slots[SETS][WAYS];
Request requests[REQUEST_ENTRIES];
Episode episodes[MAX_EPISODES];
uint8_t fill_signature;
uint64_t episode_clock;

int model_index_for(uint16_t key) {
  return static_cast<int>(key) & (MODEL_ENTRIES - 1);
}

uint16_t current_key(uint64_t line) {
  return static_cast<uint16_t>((fill_signature ^ ((line & 63ULL) * 37ULL)) & 255ULL);
}

int find_slot(uint64_t line) {
  const int set = static_cast<int>(line & 63ULL);
  for (int way = 0; way < WAYS; ++way)
    if (slots[set][way].valid && slots[set][way].line == line) return way;
  return -1;
}

int find_episode(uint64_t anchor_line) {
  for (int i = 0; i < MAX_EPISODES; ++i)
    if (episodes[i].valid && episodes[i].anchor_line == anchor_line) return i;
  return -1;
}

void add_episode_target(Episode &e, uint64_t line) {
  if (line == e.anchor_line) return;
  for (int i = 0; i < e.count; ++i)
    if (e.targets[i] == line) return;
  if (e.count < TARGETS_PER_MODEL) e.targets[e.count++] = line;
}

int ensure_model(uint16_t key) {
  const int idx = model_index_for(key);
  Model &m = models[idx];
  if (!m.valid || m.key != key) {
    uint16_t next_generation = static_cast<uint16_t>(m.generation + 1);
    if (next_generation == 0) next_generation = 1;
    memset(&m, 0, sizeof(m));
    m.key = key;
    m.generation = next_generation;
    m.valid = true;
  }
  return idx;
}

void reinforce(uint16_t key, uint64_t line) {
  const int mi = ensure_model(key);
  Model &m = models[mi];
  int chosen = -1;
  for (int i = 0; i < TARGETS_PER_MODEL; ++i) {
    if (m.targets[i].valid && m.targets[i].line == line) {
      chosen = i;
      break;
    }
    if (!m.targets[i].valid && chosen < 0) chosen = i;
  }
  if (chosen < 0) {
    int weakest_score = 100000;
    for (int i = 0; i < TARGETS_PER_MODEL; ++i) {
      const Target &t = m.targets[i];
      const int score = static_cast<int>(t.good) - 2 * static_cast<int>(t.bad);
      if (score < weakest_score) {
        weakest_score = score;
        chosen = i;
      }
    }
    if (chosen >= 0 && m.targets[chosen].good > 0 &&
        static_cast<int>(m.targets[chosen].good) - 2 * static_cast<int>(m.targets[chosen].bad) > 0)
      return;
  }
  Target &t = m.targets[chosen];
  if (!t.valid || t.line != line) {
    memset(&t, 0, sizeof(t));
    t.line = line;
    t.valid = true;
  }
  if (t.good < 15) ++t.good;
  if (t.bad > 0) --t.bad;
}

void penalize(uint8_t model_index, uint16_t generation, uint8_t target_index, uint64_t line) {
  if (model_index >= MODEL_ENTRIES || target_index >= TARGETS_PER_MODEL) return;
  Model &m = models[model_index];
  if (!m.valid || m.generation != generation) return;
  Target &t = m.targets[target_index];
  if (!t.valid || t.line != line) return;
  if (t.bad < 15) ++t.bad;
  if (t.good > 0) --t.good;
}

void finish_episode(int episode_index) {
  if (episode_index < 0 || episode_index >= MAX_EPISODES) return;
  Episode &e = episodes[episode_index];
  if (!e.valid) return;
  for (int i = 0; i < e.count; ++i) reinforce(e.key, e.targets[i]);
  e.valid = false;
}

int start_episode(uint64_t anchor_line, uint16_t key) {
  int chosen = -1;
  for (int i = 0; i < MAX_EPISODES; ++i) {
    if (!episodes[i].valid) { chosen = i; break; }
    if (chosen < 0 || episodes[i].age < episodes[chosen].age) chosen = i;
  }
  if (episodes[chosen].valid) episodes[chosen].valid = false;
  Episode &e = episodes[chosen];
  memset(&e, 0, sizeof(e));
  e.anchor_line = anchor_line;
  e.key = key;
  e.age = ++episode_clock;
  e.valid = true;
  return chosen;
}

int request_index(uint64_t line) {
  return static_cast<int>(line & (REQUEST_ENTRIES - 1));
}

bool is_pending(uint64_t line) {
  const Request &r = requests[request_index(line)];
  return r.valid && r.line == line;
}

bool issue_candidate(uint64_t line, uint16_t key) {
  if (line == 0 || find_slot(line) >= 0 || is_pending(line)) return false;
  const int mi = model_index_for(key);
  Model &m = models[mi];
  if (!m.valid || m.key != key) return false;

  int best = -1;
  int best_score = -100000;
  for (int i = 0; i < TARGETS_PER_MODEL; ++i) {
    Target &t = m.targets[i];
    if (!t.valid || t.good < MIN_BUNDLE_SUPPORT) continue;
    const int score = static_cast<int>(t.good) - 2 * static_cast<int>(t.bad);
    if (score > best_score && find_slot(t.line) < 0 && !is_pending(t.line)) {
      best = i;
      best_score = score;
    }
  }
  if (best < 0 || best_score <= 0) return false;

  const uint64_t target = m.targets[best].line;
  if (!prefetch_line(target << 6, 1)) return false;
  Request &r = requests[request_index(target)];
  r.line = target;
  r.model_generation = m.generation;
  r.model_index = static_cast<uint8_t>(mi);
  r.target_index = static_cast<uint8_t>(best);
  r.valid = true;
  return true;
}
} // namespace

void pf_init() {
  memset(models, 0, sizeof(models));
  memset(slots, 0, sizeof(slots));
  memset(requests, 0, sizeof(requests));
  memset(episodes, 0, sizeof(episodes));
  fill_signature = 0;
  episode_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  for (int i = 0; i < MAX_EPISODES; ++i)
    if (episodes[i].valid) add_episode_target(episodes[i], line);

  const int way = find_slot(line);
  if (useful_prefetch && way >= 0) {
    Slot &s = slots[line & 63ULL][way];
    if (s.prefetched && !s.used) {
      s.used = true;
      s.episode = static_cast<int8_t>(start_episode(line, current_key(line)));
    }
  }

  const uint16_t key = current_key(line);
  issue_candidate(line, key);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  if (set < 0 || set >= SETS || way < 0 || way >= WAYS) return;
  Slot &s = slots[set][way];

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    if (s.valid && s.line == old_line && s.prefetched) {
      if (s.used) {
        finish_episode(s.episode);
      } else {
        penalize(s.model_index, s.model_generation, s.target_index, s.line);
      }
    } else if (s.valid && s.line == old_line) {
      finish_episode(s.episode);
    }
  }

  const uint64_t line = addr >> 6;
  if (s.valid && s.line == line) finish_episode(s.episode);
  memset(&s, 0, sizeof(s));
  s.line = line;
  s.valid = true;
  s.episode = -1;

  if (prefetch) {
    Request &r = requests[request_index(line)];
    if (r.valid && r.line == line) {
      s.model_index = r.model_index;
      s.model_generation = r.model_generation;
      s.target_index = r.target_index;
      r.valid = false;
    }
    s.prefetched = true;
  } else {
    Request &r = requests[request_index(line)];
    if (r.valid && r.line == line) r.valid = false;
  }

  const uint64_t evicted_line = evicted_addr >> 6;
  const uint8_t event = static_cast<uint8_t>(((set & 15) << 4) ^ (evicted_addr ? (evicted_line & 15) : 0) ^ (prefetch ? 0x5 : 0xA));
  fill_signature = static_cast<uint8_t>((static_cast<unsigned>(fill_signature) << 3) ^ event ^ (fill_signature >> 5));
}