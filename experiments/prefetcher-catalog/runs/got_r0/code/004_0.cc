#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned CONTEXT_ENTRIES = 1024;
constexpr unsigned TRACK_ENTRIES = 512;
constexpr int MAX_LOOKAHEAD = 3;
constexpr int MAX_DELTA = 32767;

struct IpState {
  uint64_t tag;
  uint64_t last_line;
  int32_t previous_delta;
  uint8_t valid;
  uint8_t have_previous;
};

// Maps (PC, previous delta) to the next observed delta.
struct DeltaContext {
  uint32_t key;
  int32_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

IpState ip_table[IP_ENTRIES];
DeltaContext context_table[CONTEXT_ENTRIES];
uint64_t tracked_line[TRACK_ENTRIES];
uint8_t tracked_state[TRACK_ENTRIES]; // 0 empty, 1 request pending, 2 resident

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

unsigned ip_index(uint64_t ip) {
  return static_cast<unsigned>(mix64(ip >> 2) % IP_ENTRIES);
}

uint32_t context_key(uint64_t ip, int32_t delta) {
  const uint64_t x = ip ^ (static_cast<uint64_t>(static_cast<uint32_t>(delta)) *
                           0x9e3779b97f4a7c15ULL);
  return static_cast<uint32_t>(mix64(x));
}

void train_context(uint32_t key, int32_t observed_delta) {
  DeltaContext &c = context_table[key % CONTEXT_ENTRIES];
  if (!c.valid || c.key != key) {
    c.key = key;
    c.next_delta = observed_delta;
    c.confidence = 1;
    c.valid = 1;
    return;
  }

  if (c.next_delta == observed_delta) {
    if (c.confidence < 3) ++c.confidence;
  } else if (c.confidence > 1) {
    --c.confidence;
  } else {
    c.next_delta = observed_delta;
    c.confidence = 1;
  }
}

bool lookup_context(uint32_t key, int32_t &delta) {
  const DeltaContext &c = context_table[key % CONTEXT_ENTRIES];
  if (!c.valid || c.key != key || c.confidence < 2) return false;
  delta = c.next_delta;
  return true;
}

unsigned track_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line) % TRACK_ENTRIES);
}

bool is_tracked(uint64_t line) {
  const unsigned i = track_index(line);
  return tracked_state[i] != 0 && tracked_line[i] == line;
}

void issue_correlated(uint64_t origin, uint64_t ip, int32_t first_delta) {
  uint64_t current = origin;
  int32_t delta = first_delta;
  const uint64_t page = origin >> 6;

  for (int step = 0; step < MAX_LOOKAHEAD; ++step) {
    if (delta == 0) break;
    const int64_t signed_current = static_cast<int64_t>(current);
    const int64_t candidate_signed = signed_current + static_cast<int64_t>(delta);
    if (candidate_signed < 0) break;
    const uint64_t candidate = static_cast<uint64_t>(candidate_signed);
    if ((candidate >> 6) != page) break;

    if (!is_tracked(candidate)) {
      if (prefetch_line(candidate << 6, 1) == 0) break;
      const unsigned i = track_index(candidate);
      tracked_line[i] = candidate;
      tracked_state[i] = 1;
    }

    current = candidate;
    if (step + 1 == MAX_LOOKAHEAD) break;
    if (!lookup_context(context_key(ip, delta), delta)) break;
  }
}
} // namespace

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(context_table, 0, sizeof(context_table));
  memset(tracked_line, 0, sizeof(tracked_line));
  memset(tracked_state, 0, sizeof(tracked_state));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  IpState &s = ip_table[ip_index(ip)];
  if (!s.valid || s.tag != ip) {
    s.tag = ip;
    s.last_line = line;
    s.previous_delta = 0;
    s.have_previous = 0;
    s.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(s.last_line);
  s.last_line = line;
  if (difference == 0 || difference > MAX_DELTA || difference < -MAX_DELTA) {
    s.have_previous = 0;
    return;
  }

  const int32_t delta = static_cast<int32_t>(difference);
  if (s.have_previous)
    train_context(context_key(ip, s.previous_delta), delta);

  s.previous_delta = delta;
  s.have_previous = 1;

  int32_t predicted_delta = 0;
  if (lookup_context(context_key(ip, delta), predicted_delta))
    issue_correlated(line, ip, predicted_delta);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const unsigned i = track_index(evicted_line);
    if (tracked_state[i] != 0 && tracked_line[i] == evicted_line)
      tracked_state[i] = 0;
  }

  const uint64_t line = addr >> 6;
  const unsigned i = track_index(line);
  if (tracked_state[i] != 0 && tracked_line[i] == line)
    tracked_state[i] = 2;
}