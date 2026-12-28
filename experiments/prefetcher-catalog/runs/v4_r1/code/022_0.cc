#include "pf_api.h"

namespace {
static const unsigned MIN_REUSE_TO_ISSUE = 1;
static const uint32_t SHADOW_TTL = 1536;
static const uint32_t L2_COOLDOWN = 96;

static const unsigned PAIR_BUCKETS = 64;
static const unsigned PAIR_WAYS = 4;
static const unsigned SHADOW_BUCKETS = 32;
static const unsigned SHADOW_WAYS = 4;
static const unsigned RES_BUCKETS = 256;
static const unsigned RES_WAYS = 3;
static const unsigned REQUESTS = 256;

struct PairEntry {
  uint64_t incoming;
  uint64_t victim;
  uint32_t last_trigger;
  uint16_t lead_avg;
  uint16_t generation;
  uint8_t reuse;
  uint8_t bad;
  uint8_t observations;
  uint8_t flags; // bit 0: valid, bit 1: trigger seen, bit 2: lead measured
};

struct ShadowEntry {
  uint64_t victim;
  uint64_t incoming;
  uint32_t tick;
  uint8_t valid;
};

struct RequestEntry {
  uint64_t line;
  uint32_t tick;
  uint16_t owner_index;
  uint16_t owner_generation;
  uint8_t state; // 1: L1 request in flight, 2: L2-only cooldown
  uint8_t late_seen;
};

struct ResidentEntry {
  uint64_t line;
  uint16_t owner_index;
  uint16_t owner_generation;
  uint16_t stamp;
  uint8_t valid;
  uint8_t prefetched;
  uint8_t useful;
};

PairEntry pairs[PAIR_BUCKETS * PAIR_WAYS];
ShadowEntry shadows[SHADOW_BUCKETS * SHADOW_WAYS];
RequestEntry requests[REQUESTS];
ResidentEntry residents[RES_BUCKETS * RES_WAYS];
uint8_t set_pressure[64];
uint32_t load_tick;
uint32_t fill_tick;
uint32_t latency_avg;
uint16_t resident_clock;

unsigned pair_bucket(uint64_t incoming) {
  return static_cast<unsigned>((incoming ^ (incoming >> 11) ^ (incoming >> 23)) & (PAIR_BUCKETS - 1));
}

unsigned shadow_bucket(uint64_t victim) {
  return static_cast<unsigned>((victim ^ (victim >> 9) ^ (victim >> 21)) & (SHADOW_BUCKETS - 1));
}

unsigned resident_bucket(uint64_t line) {
  return static_cast<unsigned>((line ^ (line >> 13) ^ (line >> 27)) & (RES_BUCKETS - 1));
}

PairEntry* find_pair(uint64_t incoming, uint64_t victim, bool create) {
  const unsigned base = pair_bucket(incoming) * PAIR_WAYS;
  PairEntry* choice = nullptr;
  int weakest = 0x7fffffff;
  for (unsigned w = 0; w < PAIR_WAYS; ++w) {
    PairEntry* p = &pairs[base + w];
    if ((p->flags & 1u) && p->incoming == incoming && p->victim == victim) return p;
    if (!(p->flags & 1u)) {
      choice = p;
      weakest = -1;
      break;
    }
    const int score = 4 * int(p->reuse) + int(p->observations) - 3 * int(p->bad);
    if (score < weakest) {
      weakest = score;
      choice = p;
    }
  }
  if (!create || choice == nullptr) return nullptr;
  uint16_t next_generation = static_cast<uint16_t>(choice->generation + 1);
  if (next_generation == 0) next_generation = 1;
  memset(choice, 0, sizeof(*choice));
  choice->incoming = incoming;
  choice->victim = victim;
  choice->generation = next_generation;
  choice->flags = 1u;
  return choice;
}

void penalize_pair(uint64_t incoming, uint64_t victim) {
  PairEntry* p = find_pair(incoming, victim, false);
  if (p == nullptr) return;
  if (p->bad < 15) ++p->bad;
  if (p->reuse > 0) --p->reuse;
}

void credit_pair(uint64_t incoming, uint64_t victim) {
  PairEntry* p = find_pair(incoming, victim, true);
  if (p->reuse < 15) ++p->reuse;
  if (p->observations < 15) ++p->observations;
  if (p->bad > 0) --p->bad;
  p->flags |= 1u;
}

void expire_shadow(ShadowEntry& s) {
  if (s.valid) penalize_pair(s.incoming, s.victim);
  s.valid = 0;
}

void process_shadow_demand(uint64_t line) {
  const unsigned base = shadow_bucket(line) * SHADOW_WAYS;
  for (unsigned w = 0; w < SHADOW_WAYS; ++w) {
    ShadowEntry& s = shadows[base + w];
    if (!s.valid) continue;
    if (static_cast<uint32_t>(load_tick - s.tick) > SHADOW_TTL) {
      expire_shadow(s);
      continue;
    }
    if (s.victim != line) continue;

    PairEntry* p = find_pair(s.incoming, s.victim, true);
    if (p->flags & 2u) {
      const uint32_t delta = load_tick - p->last_trigger;
      const uint16_t sample = static_cast<uint16_t>(std::min<uint32_t>(delta, 65535));
      if (!(p->flags & 4u)) p->lead_avg = sample;
      else p->lead_avg = static_cast<uint16_t>((3u * p->lead_avg + sample) / 4u);
      p->flags |= 4u;
    }
    credit_pair(s.incoming, s.victim);
    s.valid = 0;
    return;
  }
}

ResidentEntry* find_resident(uint64_t line) {
  const unsigned base = resident_bucket(line) * RES_WAYS;
  for (unsigned w = 0; w < RES_WAYS; ++w) {
    ResidentEntry* r = &residents[base + w];
    if (r->valid && r->line == line) return r;
  }
  return nullptr;
}

void remove_resident(uint64_t line) {
  ResidentEntry* r = find_resident(line);
  if (r == nullptr) return;
  if (r->prefetched && !r->useful && r->owner_index < PAIR_BUCKETS * PAIR_WAYS) {
    PairEntry& p = pairs[r->owner_index];
    if ((p->flags & 1u) && p.generation == r->owner_generation) {
      if (p.bad < 15) ++p.bad;
      if (p.reuse > 0) --p.reuse;
    }
  }
  r->valid = 0;
}

void install_resident(uint64_t line, bool prefetched, uint16_t owner_index, uint16_t owner_generation) {
  const unsigned base = resident_bucket(line) * RES_WAYS;
  ResidentEntry* choice = &residents[base];
  for (unsigned w = 0; w < RES_WAYS; ++w) {
    ResidentEntry* r = &residents[base + w];
    if (r->valid && r->line == line) {
      choice = r;
      break;
    }
    if (!r->valid) {
      choice = r;
      break;
    }
    if (static_cast<uint16_t>(resident_clock - r->stamp) >
        static_cast<uint16_t>(resident_clock - choice->stamp)) choice = r;
  }
  memset(choice, 0, sizeof(*choice));
  choice->line = line;
  choice->owner_index = owner_index;
  choice->owner_generation = owner_generation;
  choice->stamp = ++resident_clock;
  choice->valid = 1;
  choice->prefetched = prefetched ? 1 : 0;
}

RequestEntry* find_request(uint64_t line) {
  RequestEntry& r = requests[line & (REQUESTS - 1)];
  if (r.state != 0 && r.line == line) return &r;
  return nullptr;
}

void note_late_request(uint64_t line) {
  RequestEntry* r = find_request(line);
  if (r == nullptr || r->state != 1 || r->late_seen) return;
  r->late_seen = 1;
  if (r->owner_index < PAIR_BUCKETS * PAIR_WAYS) {
    PairEntry& p = pairs[r->owner_index];
    if ((p.flags & 1u) && p.generation == r->owner_generation) {
      if (p.bad < 15) ++p.bad;
    }
  }
}

void note_incoming_trigger(uint64_t line, PairEntry& p) {
  p.last_trigger = load_tick;
  p.flags |= 2u;
  (void)line;
}

PairEntry* best_pair(uint64_t incoming) {
  const unsigned base = pair_bucket(incoming) * PAIR_WAYS;
  PairEntry* best = nullptr;
  int best_score = -1;
  for (unsigned w = 0; w < PAIR_WAYS; ++w) {
    PairEntry* p = &pairs[base + w];
    if (!(p->flags & 1u) || p->incoming != incoming || p->reuse < MIN_REUSE_TO_ISSUE) continue;
    if (p->bad > p->reuse + 1) continue;
    const int score = 8 * int(p->reuse) + int(p->observations) - 5 * int(p->bad);
    if (score > best_score) {
      best_score = score;
      best = p;
    }
  }
  return best;
}
}

void pf_init() {
  memset(pairs, 0, sizeof(pairs));
  memset(shadows, 0, sizeof(shadows));
  memset(requests, 0, sizeof(requests));
  memset(residents, 0, sizeof(residents));
  memset(set_pressure, 0, sizeof(set_pressure));
  load_tick = 0;
  fill_tick = 0;
  latency_avg = 12;
  resident_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  ++load_tick;
  const uint64_t line = addr >> 6;

  process_shadow_demand(line);
  note_late_request(line);
  if (useful_prefetch) {
    ResidentEntry* r = find_resident(line);
    if (r != nullptr) r->useful = 1;
  }

  PairEntry* p = best_pair(line);
  if (p == nullptr) return;
  note_incoming_trigger(line, *p);

  const uint64_t victim = p->victim;
  if (find_resident(victim) != nullptr) return;
  RequestEntry* old_request = find_request(victim);
  if (old_request != nullptr) {
    if (old_request->state == 1) return;
    if (old_request->state == 2 && static_cast<uint32_t>(load_tick - old_request->tick) < L2_COOLDOWN) return;
  }

  const bool lead_known = (p->flags & 4u) != 0;
  const uint32_t lead = lead_known ? p->lead_avg : 0;
  if (lead_known && lead + 1u < latency_avg) return;

  const bool use_l2 = lead_known && lead > 4u * latency_avg && set_pressure[victim & 63u] >= 10;
  const int fill_l1 = use_l2 ? 0 : 1;
  if (prefetch_line(victim << 6, fill_l1) == 0) return;

  RequestEntry& request = requests[victim & (REQUESTS - 1)];
  request.line = victim;
  request.tick = load_tick;
  request.owner_index = static_cast<uint16_t>(p - pairs);
  request.owner_generation = p->generation;
  request.state = use_l2 ? 2 : 1;
  request.late_seen = 0;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  ++fill_tick;
  const uint64_t line = addr >> 6;

  if (evicted_addr != 0) remove_resident(evicted_addr >> 6);

  uint16_t owner_index = 0xffffu;
  uint16_t owner_generation = 0;
  RequestEntry* request = find_request(line);
  if (request != nullptr && request->state == 1) {
    if (prefetch) {
      const uint32_t elapsed = std::max<uint32_t>(1, load_tick - request->tick);
      latency_avg = (3u * latency_avg + std::min<uint32_t>(elapsed, 65535)) / 4u;
      if (latency_avg == 0) latency_avg = 1;
      owner_index = request->owner_index;
      owner_generation = request->owner_generation;
    }
    request->state = 0;
  }

  install_resident(line, prefetch != 0, owner_index, owner_generation);

  if (evicted_addr != 0) {
    const uint64_t victim = evicted_addr >> 6;
    const unsigned base = shadow_bucket(victim) * SHADOW_WAYS;
    ShadowEntry* choice = nullptr;
    for (unsigned w = 0; w < SHADOW_WAYS; ++w) {
      ShadowEntry* s = &shadows[base + w];
      if (s->valid && s->victim == victim) {
        choice = s;
        break;
      }
      if (!s->valid && choice == nullptr) choice = s;
    }
    if (choice == nullptr) {
      choice = &shadows[base];
      for (unsigned w = 1; w < SHADOW_WAYS; ++w) {
        ShadowEntry* s = &shadows[base + w];
        if (static_cast<uint32_t>(load_tick - s->tick) > static_cast<uint32_t>(load_tick - choice->tick)) choice = s;
      }
    }
    if (choice->valid) expire_shadow(*choice);
    const uint64_t incoming = line;
    PairEntry* pair = find_pair(incoming, victim, true);
    if (pair->observations < 15) ++pair->observations;
    choice->victim = victim;
    choice->incoming = incoming;
    choice->tick = load_tick;
    choice->valid = 1;
  }

  if (!prefetch) {
    const unsigned destination_set = static_cast<unsigned>(set) & 63u;
    if (set_pressure[destination_set] < 15) ++set_pressure[destination_set];
    if (evicted_addr != 0) {
      const unsigned evicted_set = static_cast<unsigned>((evicted_addr >> 6) & 63u);
      if (set_pressure[evicted_set] < 15) ++set_pressure[evicted_set];
    }
    if ((fill_tick & 63u) == 0) {
      for (unsigned s = 0; s < 64; ++s) if (set_pressure[s] > 0) --set_pressure[s];
    }
  }
}