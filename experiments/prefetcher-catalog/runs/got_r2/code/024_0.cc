#include "pf_api.h"

namespace {
constexpr int PC_SIZE = 256;
constexpr int MODEL_SIZE = 1024;
constexpr int TRACK_SIZE = 512;
constexpr int MAX_CHAIN = 3;

struct PcState {
  uint64_t tag;
  uint64_t last_line;
  int32_t previous_delta;
  int32_t padding;
  uint8_t valid;
  uint8_t have_last;
  uint8_t have_delta;
};

struct ModelEntry {
  uint64_t key;
  int32_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint8_t valid;
};

static_assert(sizeof(PcState) * PC_SIZE + sizeof(ModelEntry) * MODEL_SIZE +
                  sizeof(TrackEntry) * TRACK_SIZE <= 32768,
              "prefetcher metadata exceeds budget");

PcState pc_state[PC_SIZE];
ModelEntry model[MODEL_SIZE];
TrackEntry tracked[TRACK_SIZE];
uint16_t useful_count;
uint16_t wasted_count;

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= UINT64_C(0xbf58476d1ce4e5b9);
  x ^= x >> 27;
  x *= UINT64_C(0x94d049bb133111eb);
  x ^= x >> 31;
  return x;
}

uint64_t context_key(uint64_t ip, int32_t delta) {
  const uint64_t d = static_cast<uint32_t>(delta);
  return mix64(ip ^ mix64(d + UINT64_C(0x9e3779b97f4a7c15)));
}

TrackEntry &track_slot(uint64_t line) {
  return tracked[line % TRACK_SIZE];
}

bool is_tracked(uint64_t line) {
  const TrackEntry &t = tracked[line % TRACK_SIZE];
  return t.valid && t.line == line;
}

void feedback(bool useful) {
  if (useful_count >= 240 || wasted_count >= 240) {
    useful_count = static_cast<uint16_t>(useful_count / 2);
    wasted_count = static_cast<uint16_t>(wasted_count / 2);
  }
  if (useful) {
    if (useful_count != UINT16_MAX) ++useful_count;
  } else {
    if (wasted_count != UINT16_MAX) ++wasted_count;
  }
}

void resolve(uint64_t line, int result) {
  TrackEntry &t = track_slot(line);
  if (!t.valid || t.line != line) return;
  if (result >= 0) feedback(result != 0);
  t.valid = 0;
}

void train(uint64_t ip, int32_t context_delta, int32_t observed_delta) {
  const uint64_t key = context_key(ip, context_delta);
  ModelEntry &e = model[key % MODEL_SIZE];
  if (!e.valid || e.key != key) {
    e.key = key;
    e.next_delta = observed_delta;
    e.confidence = 1;
    e.valid = 1;
    return;
  }
  if (e.next_delta == observed_delta) {
    if (e.confidence < 3) ++e.confidence;
  } else {
    e.next_delta = observed_delta;
    e.confidence = 1;
  }
}

bool lookup(uint64_t ip, int32_t context_delta, int minimum_confidence,
            int32_t &next_delta) {
  const uint64_t key = context_key(ip, context_delta);
  const ModelEntry &e = model[key % MODEL_SIZE];
  if (!e.valid || e.key != key || e.confidence < minimum_confidence)
    return false;
  next_delta = e.next_delta;
  return true;
}

bool add_delta(uint64_t line, int32_t delta, uint64_t &target) {
  if (delta > 0) {
    const uint64_t d = static_cast<uint32_t>(delta);
    if (line > (UINT64_MAX >> 6) - d) return false;
    target = line + d;
  } else if (delta < 0) {
    const uint64_t d = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (line < d) return false;
    target = line - d;
  } else {
    return false;
  }
  return target <= (UINT64_MAX >> 6);
}

int allowed_chain() {
  const unsigned total = static_cast<unsigned>(useful_count) + wasted_count;
  if (total < 8) return 2;
  const unsigned accuracy = 100U * useful_count / total;
  if (accuracy < 25) return 1;
  if (accuracy < 50) return 2;
  return MAX_CHAIN;
}

void predict(uint64_t ip, uint64_t line, int32_t context_delta) {
  const int chain_limit = allowed_chain();
  bool l1_used = false;
  uint64_t issued_lines[MAX_CHAIN] = {};
  int issued_count = 0;
  uint64_t current = line;
  int32_t context = context_delta;

  for (int depth = 0; depth < chain_limit; ++depth) {
    int32_t next_delta = 0;
    const int minimum_confidence = (depth == 0) ? 2 : 3;
    if (!lookup(ip, context, minimum_confidence, next_delta)) break;

    uint64_t target = 0;
    if (!add_delta(current, next_delta, target)) break;

    bool duplicate = (target == line);
    for (int i = 0; i < issued_count; ++i)
      duplicate = duplicate || issued_lines[i] == target;
    if (!duplicate && issued_count < MAX_CHAIN && !is_tracked(target)) {
      const int fill_l1 = l1_used ? 0 : 1;
      if (prefetch_line(target << 6, fill_l1) != 0) {
        issued_lines[issued_count++] = target;
        if (fill_l1) {
          TrackEntry &t = track_slot(target);
          t.line = target;
          t.valid = 1;
          l1_used = true;
        }
      }
    }

    current = target;
    context = next_delta;
  }
}
}  // namespace

void pf_init() {
  memset(pc_state, 0, sizeof(pc_state));
  memset(model, 0, sizeof(model));
  memset(tracked, 0, sizeof(tracked));
  useful_count = 0;
  wasted_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  // A demand consumes any outstanding L1 tracking; only an explicitly useful
  // prefetched hit contributes positive feedback.
  if (is_tracked(line)) resolve(line, useful_prefetch ? 1 : -1);

  PcState &s = pc_state[ip % PC_SIZE];
  if (!s.valid || s.tag != ip) {
    memset(&s, 0, sizeof(s));
    s.tag = ip;
    s.valid = 1;
  }

  bool can_predict = false;
  int32_t current_delta = 0;
  if (s.have_last) {
    if (line >= s.last_line && line - s.last_line <= 256) {
      current_delta = static_cast<int32_t>(line - s.last_line);
      can_predict = true;
    } else if (line < s.last_line && s.last_line - line <= 256) {
      current_delta = -static_cast<int32_t>(s.last_line - line);
      can_predict = true;
    }

    if (can_predict && s.have_delta)
      train(ip, s.previous_delta, current_delta);
  }

  s.last_line = line;
  s.have_last = 1;
  if (can_predict) {
    s.previous_delta = current_delta;
    s.have_delta = 1;
    predict(ip, line, current_delta);
  } else {
    s.have_delta = 0;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve(evicted_addr >> 6, 0);
}