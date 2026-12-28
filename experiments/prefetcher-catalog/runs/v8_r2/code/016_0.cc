#include "pf_api.h"

namespace {
#define WAVE_WINDOW 96

constexpr uint32_t ACTIVE_CAPACITY = 128;
constexpr uint32_t CONTEXTS = 4 * 8;
constexpr uint32_t CANDIDATE_WAYS = 8;
constexpr uint32_t REQUEST_BUCKETS = 256;
constexpr uint32_t REQUEST_WAYS = 2;
constexpr uint32_t SETS = 64;
constexpr uint32_t WAYS = 12;
constexpr uint32_t ACCEPTED_LIFETIME = 512;
constexpr uint32_t REFUSED_LIFETIME = 8;
constexpr uint32_t OBSERVATION_LOADS = WAVE_WINDOW * 2;
constexpr uint32_t RATE_SCALE = 65536;

struct Candidate {
  uint64_t recent_pages[4];
  uint8_t target_offset;
  uint8_t support;
  uint8_t useful;
  uint8_t avg_event_lead;
  uint8_t avg_demand_lag;
  uint8_t page_next;
  uint8_t valid;
};

struct Anchor {
  uint64_t page_tag;
  uint64_t trained_targets;
  uint32_t stamp;
  uint8_t source_band;
  uint8_t wave;
  uint8_t valid;
};

struct RequestEntry {
  uint64_t line;
  uint32_t stamp;
  uint16_t context;
  uint8_t candidate;
  uint8_t accepted;
  uint8_t valid;
};

Candidate candidates[CONTEXTS][CANDIDATE_WAYS];
Anchor anchors[ACTIVE_CAPACITY];
RequestEntry requests[REQUEST_BUCKETS * REQUEST_WAYS];
uint64_t resident_lines[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint8_t resident_prefetched[SETS * WAYS];
uint32_t load_clock;
uint32_t short_miss_rate;
uint32_t long_miss_rate;

uint32_t request_bucket(uint64_t line) {
  return static_cast<uint32_t>((line * 11400714819323198485ULL >> 56) &
                               (REQUEST_BUCKETS - 1));
}

uint8_t current_wave() {
  const int64_t delta = static_cast<int64_t>(short_miss_rate) -
                        static_cast<int64_t>(long_miss_rate);
  if (short_miss_rate < RATE_SCALE * 18 / 100 && delta < RATE_SCALE * 3 / 100)
    return 0;
  if (short_miss_rate > long_miss_rate + RATE_SCALE * 4 / 100 &&
      short_miss_rate > RATE_SCALE * 12 / 100)
    return 1;
  if (short_miss_rate > RATE_SCALE * 35 / 100)
    return 2;
  return 3;
}

bool line_is_resident(uint64_t line) {
  const uint32_t base = static_cast<uint32_t>(line & (SETS - 1)) * WAYS;
  for (uint32_t w = 0; w < WAYS; ++w) {
    const uint32_t i = base + w;
    if (resident_valid[i] && resident_lines[i] == line) return true;
  }
  return false;
}

bool request_expired(const RequestEntry& r) {
  const uint32_t lifetime = r.accepted ? ACCEPTED_LIFETIME : REFUSED_LIFETIME;
  return static_cast<uint32_t>(load_clock - r.stamp) > lifetime;
}

int find_request(uint64_t line) {
  const uint32_t base = request_bucket(line) * REQUEST_WAYS;
  for (uint32_t w = 0; w < REQUEST_WAYS; ++w) {
    RequestEntry& r = requests[base + w];
    if (r.valid && request_expired(r)) r.valid = 0;
    if (r.valid && r.line == line) return static_cast<int>(base + w);
  }
  return -1;
}

void remember_request(uint64_t line, bool accepted, uint16_t context,
                      uint8_t candidate) {
  const uint32_t base = request_bucket(line) * REQUEST_WAYS;
  int victim = -1;
  for (uint32_t w = 0; w < REQUEST_WAYS; ++w) {
    const uint32_t i = base + w;
    RequestEntry& r = requests[i];
    if (r.valid && request_expired(r)) r.valid = 0;
    if (r.valid && r.line == line) {
      victim = static_cast<int>(i);
      break;
    }
    if (!r.valid && victim < 0) victim = static_cast<int>(i);
  }
  if (victim < 0) {
    victim = static_cast<int>(base);
    if (static_cast<uint32_t>(load_clock - requests[base + 1].stamp) >
        static_cast<uint32_t>(load_clock - requests[base].stamp))
      victim = static_cast<int>(base + 1);
  }
  RequestEntry& r = requests[victim];
  r.line = line;
  r.stamp = load_clock;
  r.context = context;
  r.candidate = candidate;
  r.accepted = accepted ? 1 : 0;
  r.valid = 1;
}

bool page_seen_recently(const Candidate& c, uint64_t page_tag) {
  for (int i = 0; i < 4; ++i)
    if (c.recent_pages[i] == page_tag) return true;
  return false;
}

void train_candidate(uint16_t context, uint8_t target_offset,
                     uint64_t page_tag, uint8_t event_lead) {
  Candidate* row = candidates[context];
  int slot = -1;
  for (uint32_t i = 0; i < CANDIDATE_WAYS; ++i) {
    if (row[i].valid && row[i].target_offset == target_offset) {
      slot = static_cast<int>(i);
      break;
    }
  }
  if (slot < 0) {
    int weakest = 0;
    for (uint32_t i = 0; i < CANDIDATE_WAYS; ++i) {
      if (!row[i].valid) {
        weakest = static_cast<int>(i);
        break;
      }
      const int score_i = static_cast<int>(row[i].support) * 4 + row[i].useful;
      const int score_w = static_cast<int>(row[weakest].support) * 4 +
                          row[weakest].useful;
      if (score_i < score_w) weakest = static_cast<int>(i);
    }
    slot = weakest;
    memset(&row[slot], 0, sizeof(row[slot]));
    row[slot].valid = 1;
    row[slot].target_offset = target_offset;
  }

  Candidate& c = row[slot];
  if (page_seen_recently(c, page_tag)) return;
  c.recent_pages[c.page_next] = page_tag;
  c.page_next = static_cast<uint8_t>((c.page_next + 1U) & 3U);
  if (c.support < 15) ++c.support;
  if (c.support == 1) {
    c.avg_event_lead = event_lead;
  } else {
    c.avg_event_lead = static_cast<uint8_t>(
        (static_cast<unsigned>(c.avg_event_lead) * 3U + event_lead + 2U) / 4U);
  }
}

void record_useful(int request_index) {
  if (request_index < 0) return;
  const RequestEntry& r = requests[request_index];
  if (!r.valid || !r.accepted || r.context >= CONTEXTS ||
      r.candidate >= CANDIDATE_WAYS)
    return;
  Candidate& c = candidates[r.context][r.candidate];
  if (!c.valid || c.target_offset != (r.line & 63U)) return;
  if (c.useful < 15) ++c.useful;
  const uint32_t lag = static_cast<uint32_t>(load_clock - r.stamp);
  const uint8_t capped_lag = static_cast<uint8_t>(lag > 255 ? 255 : lag);
  if (c.useful == 1) {
    c.avg_demand_lag = capped_lag;
  } else {
    c.avg_demand_lag = static_cast<uint8_t>(
        (static_cast<unsigned>(c.avg_demand_lag) * 3U + capped_lag + 2U) / 4U);
  }
}

void train_from_anchors(uint64_t page_tag, uint8_t target_offset) {
  const uint64_t target_bit = 1ULL << target_offset;
  for (uint32_t i = 0; i < ACTIVE_CAPACITY; ++i) {
    Anchor& a = anchors[i];
    if (!a.valid || a.page_tag != page_tag ||
        static_cast<uint32_t>(load_clock - a.stamp) > OBSERVATION_LOADS)
      continue;
    if (a.trained_targets & target_bit) continue;
    a.trained_targets |= target_bit;
    if (a.source_band == (target_offset >> 3)) continue;
    const uint32_t lead = static_cast<uint32_t>(load_clock - a.stamp);
    const uint8_t capped_lead = static_cast<uint8_t>(lead > 255 ? 255 : lead);
    const uint16_t context = static_cast<uint16_t>(a.wave * 8U + a.source_band);
    train_candidate(context, target_offset, page_tag, capped_lead);
  }
}

void add_anchor(uint64_t page_tag, uint8_t source_band, uint8_t wave) {
  Anchor& a = anchors[load_clock % ACTIVE_CAPACITY];
  a.page_tag = page_tag;
  a.trained_targets = 0;
  a.stamp = load_clock;
  a.source_band = source_band;
  a.wave = wave;
  a.valid = 1;
}
}

void pf_init() {
  memset(candidates, 0, sizeof(candidates));
  memset(anchors, 0, sizeof(anchors));
  memset(requests, 0, sizeof(requests));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(resident_prefetched, 0, sizeof(resident_prefetched));
  load_clock = 0;
  short_miss_rate = 0;
  long_miss_rate = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_clock;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63U);
  const bool miss = cache_hit == 0;

  const int64_t sample = miss ? RATE_SCALE : 0;
  short_miss_rate = static_cast<uint32_t>(
      static_cast<int64_t>(short_miss_rate) +
      (sample - static_cast<int64_t>(short_miss_rate)) / WAVE_WINDOW);
  long_miss_rate = static_cast<uint32_t>(
      static_cast<int64_t>(long_miss_rate) +
      (sample - static_cast<int64_t>(long_miss_rate)) / (WAVE_WINDOW * 4));
  const uint8_t wave = current_wave();

  const int matched = find_request(line);
  if (matched >= 0) {
    if (useful_prefetch) record_useful(matched);
    requests[matched].valid = 0;
  }

  if (miss) {
    train_from_anchors(page_tag, offset);
    add_anchor(page_tag, static_cast<uint8_t>(offset >> 3), wave);
  }

  // Quiet periods still update the model, but avoid adding speculative traffic.
  if (wave != 0) {
    const uint8_t source_band = static_cast<uint8_t>(offset >> 3);
    const uint16_t context = static_cast<uint16_t>(wave * 8U + source_band);
    Candidate* row = candidates[context];
    int best = -1;
    int best_score = -1;
    for (uint32_t i = 0; i < CANDIDATE_WAYS; ++i) {
      const Candidate& c = row[i];
      if (!c.valid || c.support < 2 || c.target_offset == offset) continue;
      const uint64_t target = (page_tag << 6) | c.target_offset;
      if (line_is_resident(target) || find_request(target) >= 0) continue;
      const int score = static_cast<int>(c.support) * 8 +
                        static_cast<int>(c.useful) * 3 +
                        static_cast<int>(c.avg_event_lead) / 8;
      if (score > best_score) {
        best_score = score;
        best = static_cast<int>(i);
      }
    }
    if (best >= 0) {
      Candidate& c = row[best];
      const uint64_t target = (page_tag << 6) | c.target_offset;
      const bool established = c.support >= 3 && c.useful >= 2 &&
                               c.avg_event_lead >= 6;
      const int fill_l1 = established ? 1 : 0;
      const bool accepted = prefetch_line(target << 6, fill_l1) != 0;
      remember_request(target, accepted, context, static_cast<uint8_t>(best));
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;
  if (set < 0 || set >= static_cast<int>(SETS) ||
      way < 0 || way >= static_cast<int>(WAYS))
    return;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const uint32_t old_set = static_cast<uint32_t>(old_line & (SETS - 1));
    for (uint32_t w = 0; w < WAYS; ++w) {
      const uint32_t i = old_set * WAYS + w;
      if (resident_valid[i] && resident_lines[i] == old_line) {
        resident_valid[i] = 0;
        resident_prefetched[i] = 0;
        break;
      }
    }
    const int old_request = find_request(old_line);
    if (old_request >= 0) requests[old_request].valid = 0;
  }

  const uint32_t slot = static_cast<uint32_t>(set) * WAYS +
                        static_cast<uint32_t>(way);
  resident_lines[slot] = line;
  resident_valid[slot] = 1;
  resident_prefetched[slot] = prefetch ? 1 : 0;

  // Keep a prefetched line's request record until demand, so usefulness can train the model.
  if (!prefetch) {
    const int request = find_request(line);
    if (request >= 0) requests[request].valid = 0;
  }
}