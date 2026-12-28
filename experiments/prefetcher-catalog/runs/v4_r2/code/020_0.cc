#include "pf_api.h"

namespace {

#define PREFETCH_MARGIN 3

constexpr unsigned COHORTS = 128;
constexpr unsigned CANDIDATES = 4;
constexpr unsigned MISS_HISTORY = 128;
constexpr unsigned REQUESTS = 128;
constexpr unsigned FORECASTS = 32;

struct Candidate {
  uint64_t line;
  uint16_t offset;
  uint16_t delay;
  uint8_t support;
  uint8_t useful;
  uint8_t bad;
  uint8_t late;
  bool valid;
};

struct Cohort {
  uint64_t signature;
  uint64_t last_event;
  Candidate candidate[CANDIDATES];
  bool valid;
};

struct MissRecord {
  uint64_t line;
  uint64_t event;
  bool valid;
};

struct RequestRecord {
  uint64_t line;
  uint64_t issue_event;
  uint8_t cohort;
  uint8_t candidate;
  bool valid;
  bool filled;
  bool used;
  bool late;
};

struct Forecast {
  uint64_t line;
  uint64_t target_event;
  uint8_t cohort;
  uint8_t candidate;
  bool valid;
};

Cohort cohorts[COHORTS];
MissRecord miss_history[MISS_HISTORY];
RequestRecord requests[REQUESTS];
Forecast forecasts[FORECASTS];
uint16_t set_sketch[4];
uint8_t bucket_misses[4];
uint64_t bucket_epoch[4];
uint64_t event_number;
uint64_t last_signature;
uint64_t last_window_epoch;
unsigned miss_cursor;
unsigned request_cursor;
unsigned forecast_cursor;
bool have_signature;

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

unsigned cohort_index(uint64_t signature) {
  return static_cast<unsigned>(mix64(signature) % COHORTS);
}

uint64_t make_signature() {
  uint64_t x = 0x9e3779b97f4a7c15ULL;
  for (unsigned i = 0; i < 4; ++i) {
    uint64_t part = static_cast<uint64_t>(set_sketch[i]) |
                    (static_cast<uint64_t>(bucket_misses[i]) << 16) |
                    (static_cast<uint64_t>(i) << 24);
    x = mix64(x ^ (part + 0x9e3779b97f4a7c15ULL * (i + 1)));
  }
  x ^= static_cast<uint64_t>(event_number >> 4) & 3ULL;
  return mix64(x);
}

Cohort *find_cohort(uint64_t signature) {
  Cohort &c = cohorts[cohort_index(signature)];
  if (c.valid && c.signature == signature) return &c;
  return nullptr;
}

Cohort &get_cohort(uint64_t signature) {
  unsigned index = cohort_index(signature);
  Cohort &c = cohorts[index];
  if (!c.valid || c.signature != signature) {
    memset(&c, 0, sizeof(c));
    c.signature = signature;
    c.valid = true;
  }
  return c;
}

void add_saturating(uint8_t &v, uint8_t limit = 15) {
  if (v < limit) ++v;
}

void learn_miss(Cohort &c, uint64_t line, uint64_t offset) {
  int slot = -1;
  for (unsigned i = 0; i < CANDIDATES; ++i) {
    Candidate &a = c.candidate[i];
    if (a.valid && a.line == line) {
      unsigned n = a.support;
      if (n < 7) ++a.support;
      a.offset = static_cast<uint16_t>((static_cast<unsigned>(a.offset) * n +
                                        static_cast<unsigned>(offset)) / (n + 1));
      return;
    }
    if (!a.valid && slot < 0) slot = static_cast<int>(i);
  }
  if (slot < 0) {
    slot = 0;
    for (unsigned i = 1; i < CANDIDATES; ++i) {
      const Candidate &a = c.candidate[i];
      const Candidate &b = c.candidate[slot];
      int score_a = static_cast<int>(a.support) + static_cast<int>(a.useful) -
                    static_cast<int>(a.bad);
      int score_b = static_cast<int>(b.support) + static_cast<int>(b.useful) -
                    static_cast<int>(b.bad);
      if (score_a < score_b) slot = static_cast<int>(i);
    }
    Candidate &weak = c.candidate[slot];
    if (weak.support > 1 && weak.bad <= weak.support + weak.useful) {
      --weak.support;
      return;
    }
  }
  Candidate &a = c.candidate[slot];
  memset(&a, 0, sizeof(a));
  a.line = line;
  a.offset = static_cast<uint16_t>(std::min<uint64_t>(offset, 65535));
  a.delay = 8;
  a.support = 1;
  a.valid = true;
}

void collect_interval(Cohort &c, uint64_t start, uint64_t end) {
  for (unsigned i = 0; i < MISS_HISTORY; ++i) {
    const MissRecord &m = miss_history[i];
    if (!m.valid || m.event <= start || m.event > end) continue;
    learn_miss(c, m.line, m.event - start);
  }
}

int find_request(uint64_t line) {
  int best = -1;
  uint64_t newest = 0;
  for (unsigned i = 0; i < REQUESTS; ++i) {
    const RequestRecord &r = requests[i];
    if (r.valid && r.line == line && event_number - r.issue_event <= 512 &&
        (best < 0 || r.issue_event >= newest)) {
      best = static_cast<int>(i);
      newest = r.issue_event;
    }
  }
  return best;
}

void candidate_feedback(const RequestRecord &r, int outcome) {
  if (r.cohort >= COHORTS || r.candidate >= CANDIDATES) return;
  Candidate &c = cohorts[r.cohort].candidate[r.candidate];
  if (!c.valid || c.line != r.line) return;
  if (outcome == 1) add_saturating(c.useful);
  else add_saturating(c.bad);
}

bool recently_requested(uint64_t line) {
  int r = find_request(line);
  return r >= 0;
}

void add_forecast(uint64_t line, uint64_t target_event,
                  unsigned cohort, unsigned candidate) {
  int slot = -1;
  for (unsigned i = 0; i < FORECASTS; ++i) {
    if (!forecasts[i].valid) { slot = static_cast<int>(i); break; }
  }
  if (slot < 0) {
    slot = static_cast<int>(forecast_cursor++ % FORECASTS);
  }
  forecasts[slot].line = line;
  forecasts[slot].target_event = target_event;
  forecasts[slot].cohort = static_cast<uint8_t>(cohort);
  forecasts[slot].candidate = static_cast<uint8_t>(candidate);
  forecasts[slot].valid = true;
}

void seed_forecasts(unsigned index, Cohort &c) {
  int added = 0;
  bool selected[CANDIDATES] = {};
  while (added < 3) {
    int best = -1;
    int best_score = -100000;
    for (unsigned i = 0; i < CANDIDATES; ++i) {
      Candidate &a = c.candidate[i];
      if (selected[i] || !a.valid || a.support == 0 || a.offset == 0) continue;
      if (a.bad >= 3 && a.bad > a.useful + 1) continue;
      int score = 3 * static_cast<int>(a.support) + 2 * static_cast<int>(a.useful) -
                  2 * static_cast<int>(a.bad) - static_cast<int>(a.late);
      if (score > best_score) { best_score = score; best = static_cast<int>(i); }
    }
    if (best < 0) break;
    selected[best] = true;
    Candidate &a = c.candidate[best];
    add_forecast(a.line, event_number + a.offset, index, static_cast<unsigned>(best));
    ++added;
  }
}

void issue_forecasts() {
  int issued = 0;
  for (unsigned i = 0; i < FORECASTS && issued < 2; ++i) {
    Forecast &f = forecasts[i];
    if (!f.valid) continue;
    if (f.target_event < event_number) {
      f.valid = false;
      continue;
    }
    uint64_t lead = f.target_event - event_number;
    if (f.cohort >= COHORTS || f.candidate >= CANDIDATES) {
      f.valid = false;
      continue;
    }
    Candidate &c = cohorts[f.cohort].candidate[f.candidate];
    if (!c.valid || c.line != f.line || (c.bad >= 3 && c.bad > c.useful + 1)) {
      f.valid = false;
      continue;
    }
    uint64_t delay = c.delay ? c.delay : 8;
    if (lead > delay + PREFETCH_MARGIN) continue;
    f.valid = false;
    if (lead < delay || recently_requested(f.line)) continue;
    if (!prefetch_line(f.line << 6, 1)) continue;

    RequestRecord &r = requests[request_cursor++ % REQUESTS];
    r.line = f.line;
    r.issue_event = event_number;
    r.cohort = f.cohort;
    r.candidate = f.candidate;
    r.valid = true;
    r.filled = false;
    r.used = false;
    r.late = false;
    ++issued;
  }
}

void update_window(uint64_t line, bool miss) {
  uint64_t epoch = event_number >> 4;
  if (epoch != last_window_epoch) {
    unsigned b = static_cast<unsigned>(epoch & 3ULL);
    set_sketch[b] = 0;
    bucket_misses[b] = 0;
    bucket_epoch[b] = epoch;
    last_window_epoch = epoch;
  }
  if (!miss) return;
  unsigned set = static_cast<unsigned>(line & 63ULL);
  unsigned bucket = static_cast<unsigned>((event_number >> 4) & 3ULL);
  uint32_t h = mix32(set * 0x9e3779b9U + 0x7f4a7c15U);
  set_sketch[bucket] |= static_cast<uint16_t>(1U << (h & 15U));
  if (bucket_misses[bucket] < 15) ++bucket_misses[bucket];
  MissRecord &m = miss_history[miss_cursor++ % MISS_HISTORY];
  m.line = line;
  m.event = event_number;
  m.valid = true;
}

} // namespace

void pf_init() {
  memset(cohorts, 0, sizeof(cohorts));
  memset(miss_history, 0, sizeof(miss_history));
  memset(requests, 0, sizeof(requests));
  memset(forecasts, 0, sizeof(forecasts));
  memset(set_sketch, 0, sizeof(set_sketch));
  memset(bucket_misses, 0, sizeof(bucket_misses));
  memset(bucket_epoch, 0, sizeof(bucket_epoch));
  event_number = 0;
  last_signature = 0;
  last_window_epoch = 0;
  miss_cursor = 0;
  request_cursor = 0;
  forecast_cursor = 0;
  have_signature = false;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++event_number;
  uint64_t line = addr >> 6;

  int demand_request = find_request(line);
  if (useful_prefetch && demand_request >= 0) {
    RequestRecord &r = requests[demand_request];
    if (!r.used) {
      r.used = true;
      candidate_feedback(r, 1);
    }
  } else if (demand_request >= 0) {
    RequestRecord &r = requests[demand_request];
    if (!r.filled && !r.late) {
      r.late = true;
      candidate_feedback(r, -1);
      if (r.cohort < COHORTS && r.candidate < CANDIDATES) {
        Candidate &c = cohorts[r.cohort].candidate[r.candidate];
        if (c.valid && c.line == line) add_saturating(c.late);
      }
    }
  }

  update_window(line, cache_hit == 0);
  uint64_t signature = make_signature();
  unsigned index = cohort_index(signature);

  if (!have_signature || signature != last_signature) {
    if (!have_signature) {
      Cohort &c = get_cohort(signature);
      c.last_event = event_number;
      have_signature = true;
    } else {
      Cohort *existing = find_cohort(signature);
      if (existing == nullptr) {
        Cohort &c = get_cohort(signature);
        c.last_event = event_number;
      } else {
        uint64_t gap = event_number - existing->last_event;
        if (gap >= 24 && gap <= MISS_HISTORY) {
          uint64_t prior = existing->last_event;
          collect_interval(*existing, prior, event_number);
          index = cohort_index(signature);
          existing->last_event = event_number;
          seed_forecasts(index, *existing);
        } else if (gap > MISS_HISTORY) {
          existing->last_event = event_number;
        }
      }
    }
    last_signature = signature;
  }

  // Forecasts remain active across signature changes; each load advances their
  // lead-time check, so the fill-latency signal is applied in load-event units.
  issue_forecasts();
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    int victim = find_request(evicted_addr >> 6);
    if (victim >= 0) {
      RequestRecord &r = requests[victim];
      if (r.filled && !r.used && !r.late) {
        candidate_feedback(r, -1);
        r.valid = false;
      }
    }
  }
  if (!prefetch) return;
  int ri = find_request(addr >> 6);
  if (ri < 0) return;
  RequestRecord &r = requests[ri];
  if (r.filled) return;
  r.filled = true;
  uint64_t elapsed = event_number - r.issue_event;
  if (elapsed == 0) elapsed = 1;
  if (r.cohort < COHORTS && r.candidate < CANDIDATES) {
    Candidate &c = cohorts[r.cohort].candidate[r.candidate];
    if (c.valid && c.line == r.line) {
      uint64_t old = c.delay ? c.delay : 8;
      uint64_t measured = std::min<uint64_t>(elapsed, 255);
      c.delay = static_cast<uint16_t>((3 * old + measured) / 4);
      if (c.delay == 0) c.delay = 1;
    }
  }
}