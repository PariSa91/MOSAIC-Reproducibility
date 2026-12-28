#include "pf_api.h"

namespace {

#define TIMELY_MARGIN 2

constexpr unsigned SET_COUNT = 64;
constexpr unsigned STATE_ENTRIES = 384;
constexpr unsigned CANDIDATES = 3;
constexpr unsigned TRACKED_REQUESTS = 128;
constexpr unsigned RECENT_REQUESTS = 128;
constexpr uint64_t TRACK_LIFETIME = 4096;
constexpr uint64_t RECENT_LIFETIME = 256;

struct SetHistory {
  uint64_t last_miss;
  uint64_t previous_miss;
  uint8_t outcomes;
  uint8_t depth;
};

struct Candidate {
  uint64_t line;
  uint8_t support;
  uint8_t timely;
  uint8_t late;
  uint8_t displaced;
  uint8_t wasted;
};

struct StateEntry {
  uint32_t fingerprint;
  bool valid;
  Candidate candidate[CANDIDATES];
};

// status: 0=request pending, 1=filled in L1, 2=evicted before demand use.
struct RequestTrack {
  uint64_t line;
  uint64_t issue_event;
  uint64_t fill_event;
  uint32_t fingerprint;
  uint8_t candidate_slot;
  uint8_t status;
  bool valid;
};

struct RecentRequest {
  uint64_t line;
  uint64_t event;
  bool valid;
};

SetHistory set_history[SET_COUNT];
StateEntry states[STATE_ENTRIES];
RequestTrack tracked[TRACKED_REQUESTS];
RecentRequest recent[RECENT_REQUESTS];
uint64_t demand_event;
unsigned recent_cursor;

uint32_t mix32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

uint32_t make_fingerprint(unsigned set, const SetHistory &h) {
  uint64_t x = h.last_miss ^ (h.previous_miss + 0x9e3779b97f4a7c15ULL);
  x ^= (static_cast<uint64_t>(h.outcomes) << 19);
  x ^= (static_cast<uint64_t>(h.depth) << 43);
  x ^= (static_cast<uint64_t>(set) << 57);
  uint32_t fp = static_cast<uint32_t>(mix64(x));
  return fp == 0 ? 1U : fp;
}

StateEntry *lookup_state(uint32_t fingerprint, bool create) {
  StateEntry &entry = states[fingerprint % STATE_ENTRIES];
  if (!entry.valid || entry.fingerprint != fingerprint) {
    if (!create) return nullptr;
    entry.valid = true;
    entry.fingerprint = fingerprint;
    memset(entry.candidate, 0, sizeof(entry.candidate));
  }
  return &entry;
}

void learn_missed_target(uint32_t fingerprint, uint64_t line) {
  StateEntry *entry = lookup_state(fingerprint, true);
  int slot = -1;
  for (unsigned i = 0; i < CANDIDATES; ++i) {
    if (entry->candidate[i].support != 0 && entry->candidate[i].line == line) {
      slot = static_cast<int>(i);
      break;
    }
  }
  if (slot < 0) {
    for (unsigned i = 0; i < CANDIDATES; ++i) {
      if (entry->candidate[i].support == 0) {
        slot = static_cast<int>(i);
        break;
      }
    }
  }
  if (slot < 0) {
    slot = 0;
    for (unsigned i = 1; i < CANDIDATES; ++i)
      if (entry->candidate[i].support < entry->candidate[slot].support)
        slot = static_cast<int>(i);
    if (entry->candidate[slot].support > 1) {
      --entry->candidate[slot].support;
      return;
    }
    memset(&entry->candidate[slot], 0, sizeof(Candidate));
  }
  Candidate &c = entry->candidate[slot];
  c.line = line;
  if (c.support < 15) ++c.support;
}

Candidate *get_candidate(uint32_t fingerprint, unsigned slot, uint64_t line) {
  StateEntry *entry = lookup_state(fingerprint, false);
  if (entry == nullptr || slot >= CANDIDATES) return nullptr;
  Candidate &c = entry->candidate[slot];
  if (c.support == 0 || c.line != line) return nullptr;
  return &c;
}

void record_outcome(uint32_t fingerprint, unsigned slot, uint64_t line,
                    unsigned outcome) {
  Candidate *c = get_candidate(fingerprint, slot, line);
  if (c == nullptr) return;
  // Periodically decay feedback so the counters continue to adapt.
  unsigned max_value = std::max(std::max(c->timely, c->late),
                                std::max(c->displaced, c->wasted));
  if (max_value >= 14) {
    c->timely = static_cast<uint8_t>(c->timely / 2);
    c->late = static_cast<uint8_t>(c->late / 2);
    c->displaced = static_cast<uint8_t>(c->displaced / 2);
    c->wasted = static_cast<uint8_t>(c->wasted / 2);
  }
  uint8_t *counter = nullptr;
  if (outcome == 0) counter = &c->timely;
  else if (outcome == 1) counter = &c->late;
  else if (outcome == 2) counter = &c->displaced;
  else counter = &c->wasted;
  if (*counter < 15) ++(*counter);
}

int find_request(uint64_t line) {
  for (unsigned i = 0; i < TRACKED_REQUESTS; ++i)
    if (tracked[i].valid && tracked[i].line == line) return static_cast<int>(i);
  return -1;
}

int allocate_request_slot() {
  int oldest = 0;
  for (unsigned i = 0; i < TRACKED_REQUESTS; ++i) {
    if (!tracked[i].valid || demand_event - tracked[i].issue_event > TRACK_LIFETIME)
      return static_cast<int>(i);
    if (tracked[i].issue_event < tracked[oldest].issue_event)
      oldest = static_cast<int>(i);
  }
  return oldest;
}

bool requested_recently(uint64_t line) {
  for (unsigned i = 0; i < RECENT_REQUESTS; ++i)
    if (recent[i].valid && recent[i].line == line &&
        demand_event - recent[i].event <= RECENT_LIFETIME)
      return true;
  return false;
}

void remember_request(uint64_t line) {
  RecentRequest &r = recent[recent_cursor++ % RECENT_REQUESTS];
  r.line = line;
  r.event = demand_event;
  r.valid = true;
}

void handle_demand_outcome(uint64_t line, int cache_hit, int useful_prefetch) {
  for (unsigned i = 0; i < TRACKED_REQUESTS; ++i) {
    RequestTrack &r = tracked[i];
    if (!r.valid || r.line != line) continue;
    if (r.status == 2) {
      record_outcome(r.fingerprint, r.candidate_slot, r.line, 2);
      r.valid = false;
    } else if (useful_prefetch) {
      uint64_t lead = demand_event - r.fill_event;
      record_outcome(r.fingerprint, r.candidate_slot, r.line,
                     lead >= static_cast<uint64_t>(TIMELY_MARGIN) ? 0U : 1U);
      r.valid = false;
    } else if (!cache_hit && r.status == 0) {
      // The demand arrived before the tracked L1 prefetch completed.
      record_outcome(r.fingerprint, r.candidate_slot, r.line, 1);
      r.valid = false;
    } else if (!cache_hit && r.status == 1) {
      // The prefetched line was no longer resident when demand reached L1.
      record_outcome(r.fingerprint, r.candidate_slot, r.line, 1);
      r.valid = false;
    }
  }
}

int choose_candidate(uint32_t fingerprint, uint64_t current_line,
                     unsigned &chosen_slot, uint64_t &chosen_line) {
  StateEntry *entry = lookup_state(fingerprint, false);
  if (entry == nullptr) return -1;
  int best = -1;
  int best_score = -100000;
  for (unsigned i = 0; i < CANDIDATES; ++i) {
    const Candidate &c = entry->candidate[i];
    if (c.support < 2 || c.line == current_line || requested_recently(c.line))
      continue;
    if (find_request(c.line) >= 0) continue;
    unsigned bad = static_cast<unsigned>(c.late) + c.displaced + c.wasted;
    int score = static_cast<int>(c.timely) * 4 - static_cast<int>(bad) * 3;
    // Support breaks ties during the initial evidence-gathering period.
    score = score * 16 + c.support;
    if (score > best_score) {
      best_score = score;
      best = static_cast<int>(i);
    }
  }
  if (best < 0) return -1;
  const Candidate &c = entry->candidate[best];
  unsigned bad = static_cast<unsigned>(c.late) + c.displaced + c.wasted;
  if (c.timely >= bad + TIMELY_MARGIN) {
    chosen_slot = static_cast<unsigned>(best);
    chosen_line = c.line;
    return 1; // L1: clear positive delayed evidence.
  }
  if ((c.timely > bad) || (c.timely == bad && c.timely != 0 && c.support >= 4)) {
    chosen_slot = static_cast<unsigned>(best);
    chosen_line = c.line;
    return 0; // L2: positive, but weaker, evidence.
  }
  if (c.timely == 0 && bad == 0) {
    chosen_slot = static_cast<unsigned>(best);
    chosen_line = c.line;
    return 1; // Bootstrap a repeatedly observed miss candidate.
  }
  return -1;
}

void advance_history(SetHistory &h, uint64_t line, bool missed) {
  h.outcomes = static_cast<uint8_t>((h.outcomes << 1) | (missed ? 1U : 0U));
  if (h.depth < 8) ++h.depth;
  if (missed) {
    h.previous_miss = h.last_miss;
    h.last_miss = line;
  }
}

} // namespace

void pf_init() {
  memset(set_history, 0, sizeof(set_history));
  memset(states, 0, sizeof(states));
  memset(tracked, 0, sizeof(tracked));
  memset(recent, 0, sizeof(recent));
  demand_event = 0;
  recent_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++demand_event;
  const uint64_t line = addr >> 6;
  const unsigned set = static_cast<unsigned>(line & 63U);
  SetHistory &history = set_history[set];

  handle_demand_outcome(line, cache_hit, useful_prefetch);

  const bool context_ready = history.depth >= 3;
  const uint32_t fingerprint = context_ready ? make_fingerprint(set, history) : 0;

  if (context_ready) {
    unsigned slot = 0;
    uint64_t target_line = 0;
    const int destination = choose_candidate(fingerprint, line, slot, target_line);
    if (destination >= 0) {
      const int tracking_slot = destination == 1 ? allocate_request_slot() : -1;
      const int accepted = prefetch_line(target_line << 6, destination == 1 ? 1 : 0);
      if (accepted) {
        remember_request(target_line);
        if (destination == 1) {
          RequestTrack &r = tracked[tracking_slot];
          r.line = target_line;
          r.issue_event = demand_event;
          r.fill_event = 0;
          r.fingerprint = fingerprint;
          r.candidate_slot = static_cast<uint8_t>(slot);
          r.status = 0;
          r.valid = true;
        }
      }
    }
  }

  const bool missed = cache_hit == 0;
  if (context_ready && missed)
    learn_missed_target(fingerprint, line);
  advance_history(history, line, missed);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    for (unsigned i = 0; i < TRACKED_REQUESTS; ++i) {
      RequestTrack &r = tracked[i];
      if (r.valid && r.line == evicted_line && r.status == 1) {
        record_outcome(r.fingerprint, r.candidate_slot, r.line, 3);
        r.status = 2;
      }
    }
  }

  if (!prefetch) return;
  const int index = find_request(line);
  if (index >= 0) {
    RequestTrack &r = tracked[index];
    r.status = 1;
    r.fill_event = demand_event;
  }
}