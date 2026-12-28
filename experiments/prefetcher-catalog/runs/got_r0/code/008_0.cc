#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 256;
constexpr unsigned CORR_ENTRIES = 512;
constexpr unsigned TRACK_ENTRIES = 512;
constexpr int MAX_DELTA = 1 << 20;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t previous_delta;
  uint8_t valid;
  uint8_t have_delta;
};

struct CorrelationEntry {
  uint64_t key;
  int32_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint8_t state; // 0 empty, 1 request pending, 2 resident
};

IpEntry ip_table[IP_ENTRIES];
CorrelationEntry correlation_table[CORR_ENTRIES];
TrackEntry track_table[TRACK_ENTRIES];
uint32_t issued_count;
uint32_t useful_count;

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

uint64_t context_key(uint64_t ip, int32_t delta) {
  const uint64_t d = static_cast<uint64_t>(static_cast<int64_t>(delta));
  return mix64(ip ^ mix64(d + 0x9e3779b97f4a7c15ULL));
}

CorrelationEntry *find_context(uint64_t ip, int32_t delta) {
  const uint64_t key = context_key(ip, delta);
  CorrelationEntry &entry = correlation_table[key % CORR_ENTRIES];
  if (!entry.valid || entry.key != key)
    return nullptr;
  return &entry;
}

void train_context(uint64_t ip, int32_t previous_delta, int32_t observed_delta) {
  const uint64_t key = context_key(ip, previous_delta);
  CorrelationEntry &entry = correlation_table[key % CORR_ENTRIES];
  if (!entry.valid || entry.key != key) {
    entry.key = key;
    entry.next_delta = observed_delta;
    entry.confidence = 1;
    entry.valid = 1;
    return;
  }

  if (entry.next_delta == observed_delta) {
    if (entry.confidence < 3)
      ++entry.confidence;
  } else if (entry.confidence > 0) {
    --entry.confidence;
    if (entry.confidence == 0) {
      entry.next_delta = observed_delta;
      entry.confidence = 1;
    }
  } else {
    entry.next_delta = observed_delta;
    entry.confidence = 1;
  }
}

unsigned track_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line) % TRACK_ENTRIES);
}

bool is_tracked(uint64_t line) {
  const TrackEntry &entry = track_table[track_index(line)];
  return entry.state != 0 && entry.line == line;
}

void remember_request(uint64_t line) {
  TrackEntry &entry = track_table[track_index(line)];
  entry.line = line;
  entry.state = 1;
}

int lookahead_limit() {
  if (issued_count < 32)
    return 2;
  const uint64_t useful_percent =
      (static_cast<uint64_t>(useful_count) * 100) / issued_count;
  if (useful_percent < 20)
    return 1;
  if (useful_percent >= 55)
    return 3;
  return 2;
}

void issue_predictions(uint64_t ip, uint64_t line, int32_t first_context) {
  const uint64_t page = line >> 6;
  int64_t candidate_base = static_cast<int64_t>(line);
  int32_t context_delta = first_context;
  const int limit = lookahead_limit();

  for (int depth = 0; depth < limit; ++depth) {
    CorrelationEntry *prediction = find_context(ip, context_delta);
    if (prediction == nullptr || prediction->confidence < 2)
      break;

    const int32_t next_delta = prediction->next_delta;
    if (next_delta == 0 || next_delta > MAX_DELTA || next_delta < -MAX_DELTA)
      break;

    const int64_t candidate_signed = candidate_base + static_cast<int64_t>(next_delta);
    if (candidate_signed < 0)
      break;
    const uint64_t candidate = static_cast<uint64_t>(candidate_signed);
    if ((candidate >> 6) != page)
      break;

    if (!is_tracked(candidate)) {
      if (prefetch_line(candidate << 6, 1) == 0)
        break;
      remember_request(candidate);
      ++issued_count;
    }

    candidate_base = candidate_signed;
    context_delta = next_delta;
  }

  if (issued_count > 60000U) {
    issued_count >>= 1;
    useful_count >>= 1;
  }
}
} // namespace

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(correlation_table, 0, sizeof(correlation_table));
  memset(track_table, 0, sizeof(track_table));
  issued_count = 0;
  useful_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  if (useful_prefetch && useful_count < 0xffffffffU)
    ++useful_count;

  const uint64_t line = addr >> 6;
  IpEntry &entry = ip_table[ip_index(ip)];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.previous_delta = 0;
    entry.have_delta = 0;
    entry.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(entry.last_line);
  entry.last_line = line;
  if (difference == 0 || difference > MAX_DELTA || difference < -MAX_DELTA)
    return;

  const int32_t delta = static_cast<int32_t>(difference);
  if (entry.have_delta)
    train_context(ip, entry.previous_delta, delta);

  entry.previous_delta = delta;
  entry.have_delta = 1;
  issue_predictions(ip, line, delta);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  (void)prefetch;

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry &old = track_table[track_index(evicted_line)];
    if (old.state != 0 && old.line == evicted_line)
      old.state = 0;
  }

  const uint64_t line = addr >> 6;
  TrackEntry &entry = track_table[track_index(line)];
  if (entry.state != 0 && entry.line == line)
    entry.state = 2;
}