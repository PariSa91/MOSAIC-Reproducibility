#include "pf_api.h"

#define STORE_REUSE_WINDOW 128

namespace {
constexpr int CLASS_COUNT = 8;
constexpr int ENTRIES_PER_CLASS = 32;
constexpr int MISS_TRACK_ENTRIES = 512;
constexpr uint64_t MISS_TRACK_LIFETIME = 8192;

struct Candidate {
  uint64_t line;
  uint64_t origin_event;
  uint64_t last_event;
  uint64_t pending_until;
  uint16_t avg_delay;
  uint8_t confidence;
  bool valid;
  bool resident;
  bool awaiting_use;
  bool used_this_episode;
  bool issued_this_episode;
  bool request_pending;
};

struct RecentMiss {
  uint64_t line;
  uint64_t event;
  bool valid;
};

Candidate candidates[CLASS_COUNT][ENTRIES_PER_CLASS];
RecentMiss recent_misses[MISS_TRACK_ENTRIES];
uint64_t load_event;

int set_class(uint64_t line) {
  return static_cast<int>((line & 63ULL) >> 3);
}

Candidate* find_candidate(uint64_t line) {
  Candidate* group = candidates[set_class(line)];
  for (int i = 0; i < ENTRIES_PER_CLASS; ++i) {
    if (group[i].valid && group[i].line == line)
      return &group[i];
  }
  return nullptr;
}

Candidate* get_or_create_candidate(uint64_t line) {
  Candidate* group = candidates[set_class(line)];
  Candidate* victim = &group[0];
  for (int i = 0; i < ENTRIES_PER_CLASS; ++i) {
    Candidate& c = group[i];
    if (c.valid && c.line == line)
      return &c;
    if (!c.valid)
      return &c;
    if (c.confidence < victim->confidence ||
        (c.confidence == victim->confidence && c.last_event < victim->last_event))
      victim = &c;
  }
  *victim = Candidate{};
  victim->valid = true;
  victim->line = line;
  victim->avg_delay = 16;
  return victim;
}

bool consume_recent_load_miss(uint64_t line) {
  RecentMiss& r = recent_misses[line % MISS_TRACK_ENTRIES];
  if (r.valid && r.line == line && load_event - r.event <= MISS_TRACK_LIFETIME) {
    r.valid = false;
    return true;
  }
  return false;
}

void remember_load_miss(uint64_t line) {
  RecentMiss& r = recent_misses[line % MISS_TRACK_ENTRIES];
  r.line = line;
  r.event = load_event;
  r.valid = true;
}

void note_candidate_use(Candidate& c) {
  if (!c.awaiting_use)
    return;

  uint64_t delay = load_event - c.origin_event;
  if (delay <= STORE_REUSE_WINDOW) {
    uint16_t sample = static_cast<uint16_t>(delay);
    c.avg_delay = static_cast<uint16_t>((3U * c.avg_delay + sample + 2U) / 4U);
    if (c.confidence < 7)
      ++c.confidence;
    c.used_this_episode = true;
  } else if (c.confidence > 0) {
    --c.confidence;
  }
  c.awaiting_use = false;
}

void note_eviction(uint64_t line) {
  Candidate* c = find_candidate(line);
  if (c == nullptr)
    return;
  c->resident = false;
  c->request_pending = false;
  if (c->awaiting_use && !c->used_this_episode) {
    if (c->confidence > 0)
      --c->confidence;
    c->awaiting_use = false;
  }
}

void note_store_origin_fill(uint64_t line) {
  Candidate* c = get_or_create_candidate(line);
  c->origin_event = load_event;
  c->last_event = load_event;
  c->resident = true;
  c->awaiting_use = true;
  c->used_this_episode = false;
  c->issued_this_episode = false;
  c->request_pending = false;
  c->pending_until = 0;
  if (c->avg_delay == 0)
    c->avg_delay = 16;
}

void maybe_prefetch_for_class(uint64_t current_line) {
  Candidate* group = candidates[set_class(current_line)];
  Candidate* best = nullptr;
  uint64_t best_distance = UINT64_MAX;

  for (int i = 0; i < ENTRIES_PER_CLASS; ++i) {
    Candidate& c = group[i];
    if (!c.valid)
      continue;

    if (c.request_pending && load_event > c.pending_until)
      c.request_pending = false;

    if (c.awaiting_use && load_event - c.origin_event >
                              static_cast<uint64_t>(c.avg_delay) + STORE_REUSE_WINDOW) {
      c.awaiting_use = false;
      if (c.confidence > 0)
        --c.confidence;
    }

    if (c.line == current_line || c.confidence < 2 || !c.awaiting_use ||
        c.resident || c.request_pending || c.issued_this_episode)
      continue;

    uint64_t age = load_event - c.origin_event;
    uint64_t delay = c.avg_delay;
    uint64_t lead = delay / 3U + 1U;
    uint64_t earliest = delay > lead ? delay - lead : 0;
    if (age < earliest || age > delay)
      continue;

    uint64_t distance = delay - age;
    if (best == nullptr || c.confidence > best->confidence ||
        (c.confidence == best->confidence && distance < best_distance)) {
      best = &c;
      best_distance = distance;
    }
  }

  if (best == nullptr)
    return;

  int fill_l1 = best->confidence >= 4 ? 1 : 0;
  if (prefetch_line(best->line << 6, fill_l1) != 0) {
    best->issued_this_episode = true;
    best->request_pending = true;
    best->pending_until = load_event + 32;
  }
}
} // namespace

void pf_init() {
  memset(candidates, 0, sizeof(candidates));
  memset(recent_misses, 0, sizeof(recent_misses));
  load_event = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)useful_prefetch;
  (void)type;

  ++load_event;
  uint64_t line = addr >> 6;
  Candidate* c = find_candidate(line);
  if (c != nullptr) {
    if (cache_hit)
      c->resident = true;
    note_candidate_use(*c);
    c->last_event = load_event;
  }

  if (!cache_hit)
    remember_load_miss(line);

  maybe_prefetch_for_class(line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0)
    note_eviction(evicted_addr >> 6);

  uint64_t line = addr >> 6;
  Candidate* existing = find_candidate(line);
  if (existing != nullptr) {
    existing->resident = true;
    existing->request_pending = false;
  }

  if (prefetch)
    return;

  if (!consume_recent_load_miss(line))
    note_store_origin_fill(line);
}