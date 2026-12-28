#include "pf_api.h"

namespace {
constexpr unsigned IP_ENTRIES = 512;
constexpr unsigned CORR_ENTRIES = 512;
constexpr unsigned TRACK_SETS = 256;
constexpr unsigned TRACK_WAYS = 2;
constexpr int MAX_CHAIN = 3;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t last_delta;
  uint8_t valid;
};

struct CorrEntry {
  uint64_t ip;
  int32_t previous_delta;
  int32_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint8_t state; // 0 empty, 1 request pending, 2 resident in L1D
};

static_assert(sizeof(IpEntry) == 24, "unexpected IP entry size");
static_assert(sizeof(CorrEntry) == 24, "unexpected correlation entry size");
static_assert(sizeof(TrackEntry) == 16, "unexpected tracking entry size");
static_assert(IP_ENTRIES * sizeof(IpEntry) +
              CORR_ENTRIES * sizeof(CorrEntry) +
              TRACK_SETS * TRACK_WAYS * sizeof(TrackEntry) <= 32768,
              "metadata budget exceeded");

IpEntry ip_table[IP_ENTRIES];
CorrEntry corr_table[CORR_ENTRIES];
TrackEntry track_table[TRACK_SETS * TRACK_WAYS];

uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

unsigned corr_index(uint64_t ip, int32_t previous_delta) {
  const uint64_t delta_bits = static_cast<uint32_t>(previous_delta);
  return static_cast<unsigned>(
      mix64(ip ^ mix64(delta_bits + 0x9e3779b97f4a7c15ULL)) % CORR_ENTRIES);
}

CorrEntry *find_transition(uint64_t ip, int32_t previous_delta) {
  CorrEntry &entry = corr_table[corr_index(ip, previous_delta)];
  if (entry.valid && entry.ip == ip &&
      entry.previous_delta == previous_delta)
    return &entry;
  return nullptr;
}

void train_transition(uint64_t ip, int32_t previous_delta, int32_t next_delta) {
  if (previous_delta == 0 || next_delta == 0)
    return;

  CorrEntry &entry = corr_table[corr_index(ip, previous_delta)];
  if (entry.valid && entry.ip == ip &&
      entry.previous_delta == previous_delta) {
    if (entry.next_delta == next_delta) {
      if (entry.confidence < 3)
        ++entry.confidence;
    } else {
      entry.next_delta = next_delta;
      entry.confidence = 1;
    }
  } else {
    entry.ip = ip;
    entry.previous_delta = previous_delta;
    entry.next_delta = next_delta;
    entry.confidence = 1;
    entry.valid = 1;
  }
}

unsigned track_set(uint64_t line) {
  return static_cast<unsigned>(mix64(line) % TRACK_SETS);
}

int find_tracked(uint64_t line) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  for (unsigned way = 0; way < TRACK_WAYS; ++way) {
    const unsigned slot = base + way;
    if (track_table[slot].state != 0 && track_table[slot].line == line)
      return static_cast<int>(slot);
  }
  return -1;
}

void forget_tracked(uint64_t line) {
  const int slot = find_tracked(line);
  if (slot >= 0)
    track_table[static_cast<unsigned>(slot)].state = 0;
}

void remember_request(uint64_t line) {
  const unsigned base = track_set(line) * TRACK_WAYS;
  unsigned slot = base;
  if (track_table[base].state != 0 && track_table[base].line == line) {
    slot = base;
  } else if (track_table[base + 1].state != 0 &&
             track_table[base + 1].line == line) {
    slot = base + 1;
  } else if (track_table[base].state == 0) {
    slot = base;
  } else if (track_table[base + 1].state == 0) {
    slot = base + 1;
  } else {
    slot = base + static_cast<unsigned>((mix64(line) >> 17) & 1ULL);
  }
  track_table[slot].line = line;
  track_table[slot].state = 1;
}

void issue_correlated_chain(uint64_t ip, uint64_t line,
                            int32_t first_delta) {
  const uint64_t page = line >> 6;
  int64_t cursor = static_cast<int64_t>(line);
  int32_t delta = first_delta;

  for (int step = 0; step < MAX_CHAIN; ++step) {
    const int64_t candidate_signed = cursor + static_cast<int64_t>(delta);
    if (candidate_signed < 0)
      break;

    const uint64_t candidate = static_cast<uint64_t>(candidate_signed);
    if ((candidate >> 6) != page)
      break;

    if (find_tracked(candidate) < 0) {
      if (prefetch_line(candidate << 6, 1) == 0)
        break;
      remember_request(candidate);
    }

    cursor = candidate_signed;
    CorrEntry *next = find_transition(ip, delta);
    if (next == nullptr || next->confidence < 2)
      break;
    delta = next->next_delta;
  }
}
} // namespace

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(corr_table, 0, sizeof(corr_table));
  memset(track_table, 0, sizeof(track_table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  forget_tracked(line);

  IpEntry &entry = ip_table[ip % IP_ENTRIES];
  if (!entry.valid || entry.tag != ip) {
    entry.tag = ip;
    entry.last_line = line;
    entry.last_delta = 0;
    entry.valid = 1;
    return;
  }

  const int64_t difference = static_cast<int64_t>(line) -
                             static_cast<int64_t>(entry.last_line);
  entry.last_line = line;
  if (difference == 0 || difference > (1LL << 20) ||
      difference < -(1LL << 20)) {
    entry.last_delta = 0;
    return;
  }

  const int32_t delta = static_cast<int32_t>(difference);
  train_transition(ip, entry.last_delta, delta);
  entry.last_delta = delta;

  CorrEntry *prediction = find_transition(ip, delta);
  if (prediction != nullptr && prediction->confidence >= 2)
    issue_correlated_chain(ip, line, prediction->next_delta);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;

  if (evicted_addr != 0)
    forget_tracked(evicted_addr >> 6);

  const uint64_t line = addr >> 6;
  const int slot = find_tracked(line);
  if (slot < 0)
    return;

  if (prefetch)
    track_table[static_cast<unsigned>(slot)].state = 2;
  else
    track_table[static_cast<unsigned>(slot)].state = 0;
}