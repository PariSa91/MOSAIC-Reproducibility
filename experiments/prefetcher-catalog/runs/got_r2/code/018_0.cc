#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int TRACK_ENTRIES = 1024;
constexpr int MAX_STRIDE = 512;
constexpr int MAX_DEGREE = 4;

struct PCEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint16_t generation;
  uint8_t confidence;
  uint8_t useful;
  uint8_t wasted;
  uint8_t valid;
};

// state: 1 = L1 prefetch pending, 2 = L1 prefetch resident,
//        3 = L2-only prefetch pending.
struct TrackEntry {
  uint64_t line;
  uint16_t generation;
  uint16_t owner;
  uint16_t stamp;
  uint8_t state;
  uint8_t valid;
};

PCEntry pc_table[PC_ENTRIES];
TrackEntry tracked[TRACK_ENTRIES];
uint16_t operate_clock;

static_assert(sizeof(PCEntry) * PC_ENTRIES + sizeof(TrackEntry) * TRACK_ENTRIES <= 32768,
              "prefetcher metadata exceeds budget");

inline TrackEntry &track_slot(uint64_t line) {
  return tracked[line % TRACK_ENTRIES];
}

void add_feedback(uint16_t owner, uint16_t generation, bool useful) {
  if (owner >= PC_ENTRIES) return;
  PCEntry &e = pc_table[owner];
  if (!e.valid || e.generation != generation) return;
  if (e.useful >= 240 || e.wasted >= 240) {
    e.useful = static_cast<uint8_t>(e.useful / 2);
    e.wasted = static_cast<uint8_t>(e.wasted / 2);
  }
  uint8_t &counter = useful ? e.useful : e.wasted;
  if (counter != 255) ++counter;
}

void resolve_demand(uint64_t line, bool useful) {
  TrackEntry &t = track_slot(line);
  if (!t.valid || t.line != line) return;
  if (useful && (t.state == 1 || t.state == 2))
    add_feedback(t.owner, t.generation, true);
  t.valid = 0;
}

int prediction_degree(const PCEntry &e) {
  const int samples = static_cast<int>(e.useful) + static_cast<int>(e.wasted);
  if (samples < 6) return 2;
  const int accuracy = 100 * static_cast<int>(e.useful) / samples;
  if (accuracy < 35) return 1;
  if (accuracy < 60) return 2;
  return MAX_DEGREE;
}

bool advance_line(uint64_t line, int32_t stride, int step, uint64_t &target) {
  const int64_t delta = static_cast<int64_t>(stride) * step;
  if (delta > 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-delta);
    if (line < amount) return false;
    target = line - amount;
  }
  return true;
}

bool issue_one(PCEntry &e, int owner, uint64_t target, int fill_l1) {
  TrackEntry &t = track_slot(target);
  if (t.valid && t.line == target) {
    if (t.state != 3 || static_cast<uint16_t>(operate_clock - t.stamp) <= 256)
      return false;
    t.valid = 0;
  }

  if (prefetch_line(target << 6, fill_l1) == 0) return false;
  t.line = target;
  t.owner = static_cast<uint16_t>(owner);
  t.generation = e.generation;
  t.stamp = operate_clock;
  t.state = fill_l1 ? 1 : 3;
  t.valid = 1;
  return true;
}

void issue_predictions(PCEntry &e, int owner, uint64_t line) {
  if (e.confidence < 2 || e.stride == 0) return;
  const int degree = prediction_degree(e);
  for (int step = 1; step <= degree; ++step) {
    uint64_t target;
    if (!advance_line(line, e.stride, step, target)) break;
    // Keep the closest two predictions in L1; use L2 for farther lookahead.
    issue_one(e, owner, target, step <= 2 ? 1 : 0);
  }
}

bool get_stride(uint64_t current, uint64_t previous, int32_t &stride) {
  if (current >= previous) {
    const uint64_t distance = current - previous;
    if (distance == 0 || distance > MAX_STRIDE) return false;
    stride = static_cast<int32_t>(distance);
  } else {
    const uint64_t distance = previous - current;
    if (distance == 0 || distance > MAX_STRIDE) return false;
    stride = -static_cast<int32_t>(distance);
  }
  return true;
}
}  // namespace

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(tracked, 0, sizeof(tracked));
  operate_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++operate_clock;
  const uint64_t line = addr >> 6;
  resolve_demand(line, useful_prefetch != 0);

  const int index = static_cast<int>(ip % PC_ENTRIES);
  PCEntry &e = pc_table[index];
  if (!e.valid || e.tag != ip) {
    const uint16_t next_generation = static_cast<uint16_t>(e.generation + 1);
    memset(&e, 0, sizeof(e));
    e.tag = ip;
    e.last_line = line;
    e.generation = next_generation;
    e.valid = 1;
    return;
  }

  int32_t stride = 0;
  if (!get_stride(line, e.last_line, stride)) {
    e.stride = 0;
    e.confidence = 0;
  } else if (stride == e.stride) {
    if (e.confidence < 3) ++e.confidence;
  } else {
    e.stride = stride;
    e.confidence = 1;
  }
  e.last_line = line;
  issue_predictions(e, index, line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TrackEntry &old = track_slot(evicted_line);
    if (old.valid && old.line == evicted_line) {
      if (old.state == 2)
        add_feedback(old.owner, old.generation, false);
      old.valid = 0;
    }
  }

  const uint64_t line = addr >> 6;
  TrackEntry &t = track_slot(line);
  if (!t.valid || t.line != line) return;
  if (prefetch) {
    if (t.state == 1) t.state = 2;
  } else {
    // A demand fill raced with an outstanding prefetch for this line.
    t.valid = 0;
  }
}