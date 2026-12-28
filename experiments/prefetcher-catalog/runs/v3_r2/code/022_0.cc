#include "pf_api.h"

namespace {
constexpr uint32_t RECORD_COUNT = 512;
constexpr uint32_t LINE_BUCKETS = 128;
constexpr uint32_t WAYS_PER_LINE_BUCKET = 4;
constexpr uint32_t SIGNATURE_BUCKETS = 256;
constexpr uint32_t SIGNATURE_WAYS = 32;
constexpr uint16_t INVALID_RECORD = 0xffffU;

constexpr uint8_t VALID = 1U;
constexpr uint8_t EVICTED = 2U;
constexpr uint8_t RESIDENT = 4U;
constexpr uint8_t OUTSTANDING = 8U;
constexpr uint8_t PREFETCHED = 16U;

struct LineRecord {
  uint64_t line;
  uint32_t signature;
  uint32_t last_touch;
  uint8_t flags;
  uint8_t train_count;
  uint8_t confidence;
  uint8_t padding;
};

// 12 KiB for records and 16 KiB for the compact signature index.
LineRecord records[RECORD_COUNT];
uint16_t signature_index[SIGNATURE_BUCKETS][SIGNATURE_WAYS];
uint8_t signature_cursor[SIGNATURE_BUCKETS];
uint64_t pc_history[3];
uint32_t demand_clock;
uint32_t history_count;
uint32_t history_next;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

uint32_t line_bucket(uint64_t line) {
  return static_cast<uint32_t>(mix64(line)) & (LINE_BUCKETS - 1);
}

uint32_t phase_signature() {
  // Called before adding the current load PC: the fingerprint describes the
  // recent load-PC context leading into this load.
  uint64_t h = 0x6a09e667f3bcc909ULL;
  for (uint32_t i = 0; i < 3; ++i) {
    const uint32_t pos = (history_next + i) % 3;
    h = mix64(h ^ mix64(pc_history[pos] + 0x9e3779b97f4a7c15ULL * (i + 1)));
  }
  return static_cast<uint32_t>(h ^ (h >> 32));
}

void remember_signature(uint16_t record_index, uint32_t signature) {
  const uint32_t bucket = signature & (SIGNATURE_BUCKETS - 1);
  const uint32_t slot = signature_cursor[bucket]++ % SIGNATURE_WAYS;
  signature_index[bucket][slot] = record_index;
}

LineRecord *find_record(uint64_t line, uint16_t *found_index = nullptr) {
  const uint32_t base = line_bucket(line) * WAYS_PER_LINE_BUCKET;
  for (uint32_t way = 0; way < WAYS_PER_LINE_BUCKET; ++way) {
    const uint32_t idx = base + way;
    LineRecord &r = records[idx];
    if ((r.flags & VALID) && r.line == line) {
      if (found_index != nullptr) *found_index = static_cast<uint16_t>(idx);
      return &r;
    }
  }
  return nullptr;
}

int replacement_score(const LineRecord &r) {
  if (!(r.flags & VALID)) return -1;
  int score = static_cast<int>(r.confidence) * 4 +
              static_cast<int>(r.train_count) * 2;
  if (r.flags & EVICTED) score += 4;
  if (r.flags & OUTSTANDING) score += 8;
  if (r.flags & RESIDENT) score += 2;
  return score;
}

LineRecord &get_record(uint64_t line, uint16_t *record_index = nullptr) {
  const uint32_t base = line_bucket(line) * WAYS_PER_LINE_BUCKET;
  uint32_t victim = base;
  bool have_invalid = false;

  for (uint32_t way = 0; way < WAYS_PER_LINE_BUCKET; ++way) {
    const uint32_t idx = base + way;
    LineRecord &r = records[idx];
    if ((r.flags & VALID) && r.line == line) {
      if (record_index != nullptr) *record_index = static_cast<uint16_t>(idx);
      return r;
    }
    if (!(r.flags & VALID)) {
      victim = idx;
      have_invalid = true;
      break;
    }
    const LineRecord &current_victim = records[victim];
    const int candidate_score = replacement_score(r);
    const int victim_score = replacement_score(current_victim);
    if (candidate_score < victim_score ||
        (candidate_score == victim_score &&
         static_cast<uint32_t>(demand_clock - r.last_touch) >
             static_cast<uint32_t>(demand_clock - current_victim.last_touch)))
      victim = idx;
  }

  (void)have_invalid;
  LineRecord &r = records[victim];
  memset(&r, 0, sizeof(r));
  r.line = line;
  r.last_touch = demand_clock;
  r.flags = VALID;
  if (record_index != nullptr) *record_index = static_cast<uint16_t>(victim);
  return r;
}

void train_return(LineRecord &r, uint16_t record_index, uint32_t signature) {
  if (r.train_count == 0 || r.signature != signature) {
    r.signature = signature;
    r.train_count = 1;
    if (r.confidence > 1) --r.confidence;
    else if (r.confidence == 0) r.confidence = 1;
    remember_signature(record_index, signature);
    return;
  }

  if (r.train_count < 7) ++r.train_count;
  if (r.confidence < 7) ++r.confidence;
  remember_signature(record_index, signature);
}

void penalize_unused(LineRecord &r) {
  if (r.confidence > 0) --r.confidence;
  if (r.train_count > 1) --r.train_count;
}

bool try_phase_candidate(uint32_t signature) {
  const uint32_t bucket = signature & (SIGNATURE_BUCKETS - 1);
  LineRecord *best = nullptr;
  uint32_t best_score = 0;

  for (uint32_t way = 0; way < SIGNATURE_WAYS; ++way) {
    const uint16_t idx = signature_index[bucket][way];
    if (idx == INVALID_RECORD || idx >= RECORD_COUNT) continue;
    LineRecord &r = records[idx];
    if (!(r.flags & VALID) || r.signature != signature ||
        !(r.flags & EVICTED) || (r.flags & (RESIDENT | OUTSTANDING)) ||
        r.train_count < 2 || r.confidence < 2)
      continue;

    const uint32_t score = static_cast<uint32_t>(r.confidence) * 8U +
                           static_cast<uint32_t>(r.train_count);
    if (best == nullptr || score > best_score) {
      best = &r;
      best_score = score;
    }
  }

  if (best == nullptr) return false;
  if (prefetch_line(best->line << 6, 1) == 0) return false;
  best->flags |= OUTSTANDING;
  best->last_touch = demand_clock;
  return true;
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(signature_cursor, 0, sizeof(signature_cursor));
  memset(pc_history, 0, sizeof(pc_history));
  for (uint32_t b = 0; b < SIGNATURE_BUCKETS; ++b)
    for (uint32_t w = 0; w < SIGNATURE_WAYS; ++w)
      signature_index[b][w] = INVALID_RECORD;
  demand_clock = 0;
  history_count = 0;
  history_next = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  ++demand_clock;

  const bool phase_ready = history_count >= 3;
  const uint32_t signature = phase_ready ? phase_signature() : 0;
  const uint64_t line = addr >> 6;
  uint16_t record_index = 0;
  LineRecord *r = find_record(line, &record_index);

  if (r != nullptr) {
    r->last_touch = demand_clock;
    if ((r->flags & EVICTED) && phase_ready)
      train_return(*r, record_index, signature);
    r->flags &= static_cast<uint8_t>(~EVICTED);

    if (useful_prefetch) {
      if (r->confidence < 7) ++r->confidence;
      r->flags &= static_cast<uint8_t>(~(PREFETCHED | OUTSTANDING));
    } else if (cache_hit) {
      r->flags &= static_cast<uint8_t>(~OUTSTANDING);
    }
    if (cache_hit) r->flags |= RESIDENT;
  } else if (useful_prefetch) {
    r = &get_record(line, &record_index);
    r->flags |= RESIDENT;
    r->flags &= static_cast<uint8_t>(~(PREFETCHED | OUTSTANDING | EVICTED));
    r->confidence = 1;
  }

  // The phase-conditioned exact-return table is the selection mechanism;
  // no stride or next-line fallback is used.
  if (phase_ready) try_phase_candidate(signature);

  const uint64_t token = mix64(ip);
  pc_history[history_next] = token;
  history_next = (history_next + 1) % 3;
  if (history_count < 3) ++history_count;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  ++demand_clock;

  if (evicted_addr != 0) {
    LineRecord &old = get_record(evicted_addr >> 6);
    if (old.flags & PREFETCHED) penalize_unused(old);
    old.flags |= EVICTED;
    old.flags &= static_cast<uint8_t>(~(RESIDENT | OUTSTANDING | PREFETCHED));
    old.last_touch = demand_clock;
  }

  LineRecord &incoming = get_record(addr >> 6);
  incoming.flags |= RESIDENT;
  incoming.flags &= static_cast<uint8_t>(~(EVICTED | OUTSTANDING | PREFETCHED));
  if (prefetch) incoming.flags |= PREFETCHED;
  incoming.last_touch = demand_clock;
}