#include "pf_api.h"

namespace {
constexpr int IP_ENTRIES = 512;
constexpr int DELTA_ENTRIES = 768;
constexpr int MAX_DELTA = 32767;

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t last_delta;
  uint8_t stride_conf;
  uint8_t valid;
};

struct DeltaEntry {
  uint64_t ip;
  int32_t context_delta;
  int32_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

IpEntry ip_table[IP_ENTRIES];
DeltaEntry delta_table[DELTA_ENTRIES];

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

unsigned delta_index(uint64_t ip, int32_t context) {
  uint64_t x = mix64(ip) ^ mix64(static_cast<uint32_t>(context));
  return static_cast<unsigned>(mix64(x) % DELTA_ENTRIES);
}

void train_delta(uint64_t ip, int32_t context, int32_t observed) {
  unsigned idx = delta_index(ip, context);
  DeltaEntry &d = delta_table[idx];
  if (!d.valid || d.ip != ip || d.context_delta != context) {
    d.ip = ip;
    d.context_delta = context;
    d.next_delta = observed;
    d.confidence = 1;
    d.valid = 1;
    return;
  }
  if (d.next_delta == observed) {
    if (d.confidence < 3) ++d.confidence;
  } else {
    d.next_delta = observed;
    d.confidence = 1;
  }
}

bool get_delta(uint64_t ip, int32_t context, int32_t &next) {
  const DeltaEntry &d = delta_table[delta_index(ip, context)];
  if (d.valid && d.ip == ip && d.context_delta == context && d.confidence >= 2 && d.next_delta != 0) {
    next = d.next_delta;
    return true;
  }
  return false;
}

bool in_same_page(uint64_t original_line, int64_t candidate) {
  return candidate >= 0 &&
         (static_cast<uint64_t>(candidate) >> 6) == (original_line >> 6);
}

void issue_line(uint64_t original_line, int64_t candidate) {
  if (in_same_page(original_line, candidate))
    prefetch_line(static_cast<uint64_t>(candidate) << 6, 1);
}

void issue_stride(uint64_t line, int32_t stride) {
  const int64_t base = static_cast<int64_t>(line);
  for (int distance = 1; distance <= 3; ++distance) {
    int64_t candidate = base + static_cast<int64_t>(stride) * distance;
    if (!in_same_page(line, candidate)) break;
    issue_line(line, candidate);
  }
}

void issue_deltas(uint64_t ip, uint64_t line, int32_t first_delta) {
  const int64_t base = static_cast<int64_t>(line);
  int64_t candidate = base;
  int32_t context = first_delta;
  for (int distance = 0; distance < 3; ++distance) {
    int32_t next = 0;
    if (!get_delta(ip, context, next)) break;
    candidate += next;
    if (!in_same_page(line, candidate)) break;
    issue_line(line, candidate);
    context = next;
  }
}
} // namespace

void pf_init() {
  memset(ip_table, 0, sizeof(ip_table));
  memset(delta_table, 0, sizeof(delta_table));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;

  const uint64_t line = addr >> 6;
  IpEntry &e = ip_table[ip_index(ip)];
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.last_delta = 0;
    e.stride_conf = 0;
    e.valid = 1;
    return;
  }

  // Physical line addresses fit in signed 64-bit range on supported systems.
  const int64_t diff = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (diff < -MAX_DELTA || diff > MAX_DELTA) {
    e.last_line = line;
    e.last_delta = 0;
    e.stride_conf = 0;
    return;
  }

  const int32_t delta = static_cast<int32_t>(diff);
  const int32_t previous_delta = e.last_delta;
  const bool had_previous_delta = e.stride_conf != 0;

  if (had_previous_delta)
    train_delta(ip, previous_delta, delta);

  if (delta == 0) {
    e.stride_conf = 0;
  } else if (had_previous_delta && delta == previous_delta) {
    if (e.stride_conf < 3) ++e.stride_conf;
  } else {
    e.stride_conf = 1;
  }

  if (delta != 0 && e.stride_conf >= 2) {
    issue_stride(line, delta);
  } else if (delta != 0) {
    issue_deltas(ip, line, delta);
  }

  e.last_line = line;
  e.last_delta = delta;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  (void)evicted_addr;
}