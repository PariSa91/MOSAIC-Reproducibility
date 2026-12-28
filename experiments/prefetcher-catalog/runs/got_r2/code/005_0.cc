#include "pf_api.h"

namespace {
constexpr int PC_TABLE_SIZE = 512;
constexpr int TRACK_TABLE_SIZE = 512;
constexpr int MAX_STRIDE = 4096;

struct PcEntry {
  uint64_t ip;
  uint64_t last_line;
  int32_t stride;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint8_t valid;
};

PcEntry pc_table[PC_TABLE_SIZE];
TrackEntry tracked[TRACK_TABLE_SIZE];
uint32_t issued_count;
uint32_t useful_count;

bool make_target(uint64_t line, int32_t stride, int distance, uint64_t &target) {
  if (stride > 0) {
    const uint64_t amount = static_cast<uint64_t>(stride) * static_cast<uint64_t>(distance);
    if (line > (UINT64_MAX >> 6) - amount) return false;
    target = line + amount;
    return true;
  }
  if (stride < 0) {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int64_t>(stride)) *
                            static_cast<uint64_t>(distance);
    if (line < amount) return false;
    target = line - amount;
    return true;
  }
  return false;
}

bool is_tracked(uint64_t line) {
  const TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  return entry.valid && entry.line == line;
}

void remember_target(uint64_t line) {
  TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  entry.line = line;
  entry.valid = 1;
}

void clear_tracked(uint64_t line) {
  TrackEntry &entry = tracked[line % TRACK_TABLE_SIZE];
  if (entry.valid && entry.line == line) entry.valid = 0;
}

int useful_lookahead() {
  if (issued_count < 32) return 4;
  const uint64_t scaled_useful = static_cast<uint64_t>(useful_count) * 100;
  const uint64_t accuracy = scaled_useful / issued_count;
  if (accuracy < 20) return 2;
  if (accuracy >= 55) return 6;
  return 4;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(tracked, 0, sizeof(tracked));
  issued_count = 0;
  useful_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;

  const uint64_t line = addr >> 6;
  clear_tracked(line);

  if (useful_prefetch) {
    ++useful_count;
    if (useful_count > 2048) {
      useful_count >>= 1;
      issued_count >>= 1;
    }
  }

  PcEntry &pc = pc_table[ip % PC_TABLE_SIZE];
  if (!pc.valid || pc.ip != ip) {
    pc.ip = ip;
    pc.last_line = line;
    pc.stride = 0;
    pc.confidence = 0;
    pc.valid = 1;
    return;
  }

  if (line == pc.last_line) return;

  int32_t observed_stride = 0;
  if (line > pc.last_line) {
    const uint64_t difference = line - pc.last_line;
    if (difference <= MAX_STRIDE) observed_stride = static_cast<int32_t>(difference);
  } else {
    const uint64_t difference = pc.last_line - line;
    if (difference <= MAX_STRIDE) observed_stride = -static_cast<int32_t>(difference);
  }
  pc.last_line = line;

  if (observed_stride == 0) {
    pc.stride = 0;
    pc.confidence = 0;
    return;
  }

  if (observed_stride == pc.stride) {
    if (pc.confidence < 7) ++pc.confidence;
  } else {
    pc.stride = observed_stride;
    pc.confidence = 1;
  }

  if (pc.confidence < 2) return;

  int degree = useful_lookahead();
  if (pc.confidence < 4 && degree > 3) degree = 3;
  int issued_this_call = 0;
  for (int distance = 1; distance <= degree && issued_this_call < 8; ++distance) {
    uint64_t target = 0;
    if (!make_target(line, pc.stride, distance, target)) break;
    if (is_tracked(target)) continue;

    const int fill_l1 = (distance <= 2) ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) == 0) break;
    remember_target(target);
    ++issued_this_call;
    ++issued_count;

    if (issued_count > 4096) {
      issued_count >>= 1;
      useful_count >>= 1;
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) clear_tracked(evicted_addr >> 6);
}