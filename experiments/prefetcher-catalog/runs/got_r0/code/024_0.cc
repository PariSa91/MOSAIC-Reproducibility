#include "pf_api.h"

namespace {
constexpr unsigned HISTORY_ENTRIES = 256;
constexpr unsigned TRANSITION_ENTRIES = 768;
constexpr unsigned TRACK_ENTRIES = 384;

struct HistoryEntry {
  uint64_t ip;
  uint64_t last_line;
  uint8_t valid;
};

struct TransitionEntry {
  uint64_t key;
  uint64_t next_line;
  uint8_t confidence;
  uint8_t valid;
};

// state 1: request accepted but not yet filled; state 2: line is resident.
struct TrackedLine {
  uint64_t line;
  uint32_t age;
  uint8_t state;
  uint8_t valid;
};

HistoryEntry histories[HISTORY_ENTRIES];
TransitionEntry transitions[TRANSITION_ENTRIES];
TrackedLine tracked[TRACK_ENTRIES];
uint32_t operation_count;

static_assert(sizeof(HistoryEntry) == 24, "unexpected history entry size");
static_assert(sizeof(TransitionEntry) == 24, "unexpected transition entry size");
static_assert(sizeof(TrackedLine) == 16, "unexpected tracked-line size");
static_assert(sizeof(histories) + sizeof(transitions) + sizeof(tracked) +
                  sizeof(operation_count) <= 32768,
              "metadata budget exceeded");

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

uint64_t context_key(uint64_t ip, uint64_t line) {
  return mix64(ip ^ mix64(line + 0x9e3779b97f4a7c15ULL));
}

void train(uint64_t key, uint64_t next_line) {
  TransitionEntry &entry = transitions[key % TRANSITION_ENTRIES];
  if (!entry.valid || entry.key != key) {
    entry.key = key;
    entry.next_line = next_line;
    entry.confidence = 1;
    entry.valid = 1;
    return;
  }

  if (entry.next_line == next_line) {
    if (entry.confidence < 3)
      ++entry.confidence;
  } else {
    entry.next_line = next_line;
    entry.confidence = 1;
  }
}

bool predict(uint64_t key, uint64_t &next_line, uint8_t &confidence) {
  const TransitionEntry &entry = transitions[key % TRANSITION_ENTRIES];
  if (!entry.valid || entry.key != key)
    return false;
  next_line = entry.next_line;
  confidence = entry.confidence;
  return true;
}

bool is_tracked(uint64_t line) {
  TrackedLine &entry = tracked[mix64(line) % TRACK_ENTRIES];
  if (!entry.valid || entry.line != line)
    return false;

  if (entry.state == 1 &&
      static_cast<uint32_t>(operation_count - entry.age) > 512) {
    entry.valid = 0;
    return false;
  }
  return entry.state != 0;
}

void try_prefetch(uint64_t line) {
  if (is_tracked(line))
    return;

  if (prefetch_line(line << 6, 1) != 0) {
    TrackedLine &entry = tracked[mix64(line) % TRACK_ENTRIES];
    entry.line = line;
    entry.age = operation_count;
    entry.state = 1;
    entry.valid = 1;
  }
}

void predict_successors(uint64_t ip, uint64_t line) {
  uint64_t first_line = 0;
  uint8_t first_confidence = 0;
  if (!predict(context_key(ip, line), first_line, first_confidence) ||
      first_confidence < 2 || first_line == line)
    return;

  try_prefetch(first_line);
  if (first_confidence < 3)
    return;

  uint64_t second_line = 0;
  uint8_t second_confidence = 0;
  if (predict(context_key(ip, first_line), second_line, second_confidence) &&
      second_confidence >= 3 && second_line != first_line &&
      second_line != line)
    try_prefetch(second_line);
}
} // namespace

void pf_init() {
  memset(histories, 0, sizeof(histories));
  memset(transitions, 0, sizeof(transitions));
  memset(tracked, 0, sizeof(tracked));
  operation_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;
  ++operation_count;

  const uint64_t line = addr >> 6;
  HistoryEntry &history = histories[ip % HISTORY_ENTRIES];
  if (!history.valid || history.ip != ip) {
    history.ip = ip;
    history.last_line = line;
    history.valid = 1;
  } else {
    if (history.last_line != line)
      train(context_key(ip, history.last_line), line);
    history.last_line = line;
  }

  predict_successors(ip, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;

  if (evicted_addr != 0) {
    TrackedLine &old_entry =
        tracked[mix64(evicted_addr >> 6) % TRACK_ENTRIES];
    if (old_entry.valid && old_entry.line == (evicted_addr >> 6) &&
        old_entry.state == 2)
      old_entry.valid = 0;
  }

  const uint64_t line = addr >> 6;
  TrackedLine &entry = tracked[mix64(line) % TRACK_ENTRIES];
  entry.line = line;
  entry.age = operation_count;
  entry.state = 2;
  entry.valid = 1;
}