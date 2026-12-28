#include "pf_api.h"

namespace {
#define MIN_TRANSITION_SUPPORT 2

constexpr int PREDICTOR_ENTRIES = 384;
constexpr int HISTORY_ENTRIES = 256;
constexpr int EVENT_ENTRIES = 256;
constexpr int VICTIM_ENTRIES = 256;
constexpr int L1_SETS = 64;
constexpr int L1_WAYS = 12;

struct Prediction {
  uint64_t ip;
  uint64_t source;
  uint64_t target;
  uint16_t generation;
  uint8_t support;
  uint8_t useful;
  uint8_t regret;
  uint8_t waste;
  uint8_t valid;
};
struct History {
  uint64_t ip;
  uint64_t line;
  uint8_t valid;
};
struct Event {
  uint64_t target;
  uint64_t victim;
  uint32_t age;
  uint16_t context;
  uint16_t generation;
  uint8_t state; // 0 empty, 1 awaiting L1 fill, 2 in L1, 3 L2-only exploration
};
struct VictimLink {
  uint64_t line;
  uint16_t event;
  uint8_t valid;
};

Prediction predictions[PREDICTOR_ENTRIES];
History histories[HISTORY_ENTRIES];
Event events[EVENT_ENTRIES];
VictimLink victim_links[VICTIM_ENTRIES];
uint32_t load_clock;
uint32_t decay_clock;

inline uint32_t mix32(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}
inline uint32_t prediction_hash(uint64_t ip, uint64_t line) {
  return mix32(ip ^ (line + 0x9e3779b97f4a7c15ULL)) % PREDICTOR_ENTRIES;
}
inline uint32_t event_hash(uint64_t line) { return mix32(line) & (EVENT_ENTRIES - 1); }
inline uint32_t victim_hash(uint64_t line) { return mix32(line ^ 0xd1b54a32d192ed03ULL) & (VICTIM_ENTRIES - 1); }
inline void inc_sat(uint8_t &v) { if (v != 255) ++v; }

void decay_counters() {
  for (int i = 0; i < PREDICTOR_ENTRIES; ++i) {
    Prediction &p = predictions[i];
    p.useful >>= 1;
    p.regret >>= 1;
    p.waste >>= 1;
    p.support >>= 1;
  }
}

int find_event(uint64_t target) {
  const uint32_t i = event_hash(target);
  Event &e = events[i];
  if (e.state == 0 || e.target != target) return -1;
  if (static_cast<uint32_t>(load_clock - e.age) > 256) {
    e.state = 0;
    return -1;
  }
  return static_cast<int>(i);
}

void resolve_useful(uint64_t line) {
  const int ei = find_event(line);
  if (ei < 0) return;
  Event &e = events[ei];
  if (e.state == 2 && e.context < PREDICTOR_ENTRIES) {
    Prediction &p = predictions[e.context];
    if (p.valid && p.generation == e.generation) inc_sat(p.useful);
  }
  e.state = 0;
}

void resolve_victim(uint64_t line) {
  VictimLink &link = victim_links[victim_hash(line)];
  if (!link.valid || link.line != line || link.event >= EVENT_ENTRIES) return;
  Event &e = events[link.event];
  if (e.state == 2 && e.victim == line && e.context < PREDICTOR_ENTRIES) {
    Prediction &p = predictions[e.context];
    if (p.valid && p.generation == e.generation) inc_sat(p.regret);
    e.state = 0;
    link.valid = 0;
  }
}

void train_transition(uint64_t ip, uint64_t source, uint64_t target) {
  const uint32_t idx = prediction_hash(ip, source);
  Prediction &p = predictions[idx];
  if (!p.valid || p.ip != ip || p.source != source) {
    const uint16_t next_generation = static_cast<uint16_t>(p.generation + 1);
    memset(&p, 0, sizeof(p));
    p.ip = ip;
    p.source = source;
    p.target = target;
    p.generation = next_generation;
    p.support = 1;
    p.valid = 1;
  } else if (p.target == target) {
    inc_sat(p.support);
  } else {
    p.target = target;
    p.support = 1;
  }
}

} // namespace

void pf_init() {
  memset(predictions, 0, sizeof(predictions));
  memset(histories, 0, sizeof(histories));
  memset(events, 0, sizeof(events));
  memset(victim_links, 0, sizeof(victim_links));
  load_clock = 0;
  decay_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++load_clock;
  if (++decay_clock >= 2048) {
    decay_clock = 0;
    decay_counters();
  }

  const uint64_t line = addr >> 6;
  if (useful_prefetch) resolve_useful(line);
  resolve_victim(line);

  // Learn the next line in this instruction's demand sequence. This predicts
  // an observed transition for an exact source line, without using a stride.
  const uint32_t hidx = mix32(ip) & (HISTORY_ENTRIES - 1);
  History &h = histories[hidx];
  if (h.valid && h.ip == ip && h.line != line)
    train_transition(ip, h.line, line);
  h.ip = ip;
  h.line = line;
  h.valid = 1;

  const uint32_t pidx = prediction_hash(ip, line);
  Prediction &p = predictions[pidx];
  if (!p.valid || p.ip != ip || p.source != line || p.support < MIN_TRANSITION_SUPPORT)
    return;

  const uint64_t target = p.target;
  if (target == line || find_event(target) >= 0) return;

  // Unknown contexts get an initial L1 sample. Thereafter, L1 admission needs
  // positive evidence against victim-demand regret and unused-eviction waste.
  bool fill_l1 = (p.useful == 0 && p.regret == 0 && p.waste == 0) ||
                 (p.useful > p.regret + p.waste);
  if (!fill_l1) {
    // Fixed exploration floor: occasionally sample a doubtful candidate in L2.
    if ((mix32(target ^ ip ^ load_clock) & 7) != 0) return;
  }

  if (prefetch_line(target << 6, fill_l1 ? 1 : 0) == 0) return;
  Event &e = events[event_hash(target)];
  e.target = target;
  e.victim = 0;
  e.age = load_clock;
  e.context = static_cast<uint16_t>(pidx);
  e.generation = p.generation;
  e.state = fill_l1 ? 1 : 3;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  if (prefetch) {
    const int ei = find_event(line);
    if (ei >= 0) {
      Event &e = events[ei];
      e.state = 2;
      e.age = load_clock;
      if (evicted_addr != 0) {
        e.victim = evicted_addr >> 6;
        VictimLink &link = victim_links[victim_hash(e.victim)];
        link.line = e.victim;
        link.event = static_cast<uint16_t>(ei);
        link.valid = 1;
      }
    }
  }

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int ei = find_event(old_line);
    if (ei >= 0 && events[ei].state == 2) {
      Event &e = events[ei];
      if (e.context < PREDICTOR_ENTRIES) {
        Prediction &p = predictions[e.context];
        if (p.valid && p.generation == e.generation) inc_sat(p.waste);
      }
      e.state = 0;
      VictimLink &link = victim_links[victim_hash(e.victim)];
      if (link.valid && link.event == ei) link.valid = 0;
    }
  }
}