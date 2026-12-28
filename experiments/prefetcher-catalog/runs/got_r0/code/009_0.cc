#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned CORR_ENTRIES = 512;
constexpr unsigned TRACK_ENTRIES = 512;
constexpr int MAX_DELTA = 1 << 20;
constexpr int MAX_REQUESTS_PER_CALL = 4;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};

struct CorrelationEntry {
  uint64_t key;
  int32_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint8_t state; // 0 empty, 1 request pending, 2 filled/resident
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
  return static_cast<unsigned>(mix64(ip >> 2)) & (IP_ENTRIES - 1);
}

uint64_t context_key(uint64_t ip, int32_t delta) {
  const uint64_t d = static_cast<uint64_t>(static_cast<int64_t>(delta));
  return mix64(ip ^ mix64(d + 0x9e3779b97f4a7c15ULL));
}

CorrelationEntry *find_context(uint64_t ip, int32_t delta) {
  const uint64_t key = context_key(ip, delta);
  CorrelationEntry &entry = correlation_table[key & (CORR_ENTRIES - 1)];
  if (!entry.valid || entry.key != key)
    return nullptr;
  return &entry;
}

void train_context(uint64_t ip, int32_t previous_delta, int32_t observed_delta) {
  const uint64_t key = context_key(ip, previous_delta);
  CorrelationEntry &entry = correlation_table[key & (CORR_ENTRIES - 1)];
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
  } else if (entry.confidence > 1) {
    --entry.confidence;
  } else {
    entry.next_delta = observed_delta;
    entry.confidence = 1;
  }
}

unsigned track_index(uint64_t line) {
  return static_cast<unsigned>(mix64(line)) & (TRACK_ENTRIES - 1);
}

bool is_tracked(uint64_t line) {
  const TrackEntry &entry = track_table[track_index(line)];
  return entry.state != 0 && entry.line == line;
}

void remember_line(uint64_t line, uint8_t state) {
  TrackEntry &entry = track_table[track_index(line)];
  entry.line = line;
  entry.state = state;
}

bool add_delta(uint64_t line, int32_t delta, uint64_t &result) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint32_t>(delta);
    if (line > UINT64_MAX - amount)
      return false;
    result = line + amount;
  } else if (delta < 0) {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(delta));
    if (line < amount)
      return false;
    result = line - amount;
  } else {
    return false;
  }
  return true;
}

int lookahead_limit() {
  if (issued_count < 32)
    return 2;
  const uint64_t useful_percent =
      (static_cast<uint64_t>(useful_count) * 100) / issued_count;
  if (useful_percent >= 60)
    return 3;
  if (useful_percent >= 30)
    return 2;
  return 1;
}

bool issue_one(uint64_t line, int &issued_this_call) {
  if (issued_this_call >= MAX_REQUESTS_PER_CALL)
    return false;
  if (is_tracked(line))
    return true;
  if (prefetch_line(line << 6, 1) == 0)
    return false;
  remember_line(line, 1);
  ++issued_this_call;
  ++issued_count;
  if (issued_count > 60000U) {
    issued_count >>= 1;
    useful_count >>= 1;
  }
  return true;
}

void issue_correlated(uint64_t ip, uint64_t line, int32_t context_delta,
                      int limit, int &issued_this_call) {
  uint64_t candidate_base = line;
  for (int depth = 0; depth < limit; ++depth) {
    CorrelationEntry *prediction = find_context(ip, context_delta);
    if (prediction == nullptr || prediction->confidence < 2)
      break;

    const int32_t next_delta = prediction->next_delta;
    if (next_delta == 0 || next_delta > MAX_DELTA || next_delta < -MAX_DELTA)
      break;

    uint64_t candidate;
    if (!add_delta(candidate_base, next_delta, candidate))
      break;
    if (!issue_one(candidate, issued_this_call))
      break;

    candidate_base = candidate;
    context_delta = next_delta;
  }
}

void issue_stride(uint64_t line, int32_t stride, int limit,
                  int &issued_this_call) {
  if (stride == 0)
    return;
  const uint64_t page = line >> 6;
  uint64_t candidate = line;
  for (int depth = 0; depth < limit; ++depth) {
    if (!add_delta(candidate, stride, candidate))
      break;
    if ((candidate >> 6) != page)
      break;
    if (!issue_one(candidate, issued_this_call))
      break;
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
    entry.stride = 0;
    entry.confidence = 0;
    entry.valid = 1;
    return;
  }

  int64_t difference;
  if (line >= entry.last_line) {
    const uint64_t d = line - entry.last_line;
    difference = d > static_cast<uint64_t>(MAX_DELTA) ? MAX_DELTA + 1 :
                 static_cast<int64_t>(d);
  } else {
    const uint64_t d = entry.last_line - line;
    difference = d > static_cast<uint64_t>(MAX_DELTA) ? -(MAX_DELTA + 1) :
                 -static_cast<int64_t>(d);
  }
  entry.last_line = line;
  if (difference == 0 || difference > MAX_DELTA || difference < -MAX_DELTA)
    return;

  const int32_t delta = static_cast<int32_t>(difference);
  const bool had_previous_delta = entry.confidence != 0;
  const int32_t previous_delta = entry.stride;

  if (had_previous_delta)
    train_context(ip, previous_delta, delta);

  if (delta == entry.stride) {
    if (entry.confidence < 3)
      ++entry.confidence;
  } else {
    entry.stride = delta;
    entry.confidence = 1;
  }

  const int limit = lookahead_limit();
  int issued_this_call = 0;
  if (had_previous_delta)
    issue_correlated(ip, line, delta, limit, issued_this_call);
  if (entry.confidence >= 2 && issued_this_call < MAX_REQUESTS_PER_CALL)
    issue_stride(line, entry.stride, limit, issued_this_call);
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

  remember_line(addr >> 6, 2);
}