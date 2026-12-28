#include "pf_api.h"

namespace {
constexpr int STREAMS = 512;
constexpr int PATTERNS_PER_STREAM = 2;
constexpr int TRACK_SIZE = 256;
constexpr int MAX_DELTA = 128;
constexpr int MAX_ISSUES = 4;

struct Pattern {
  int16_t first;
  int16_t second;
  int16_t next;
  uint8_t confidence;
  uint8_t age;
};

struct Stream {
  uint64_t tag;
  uint64_t last_line;
  Pattern patterns[PATTERNS_PER_STREAM];
  int16_t d1;
  int16_t d2;
  int16_t last_delta;
  uint16_t generation;
  uint8_t useful;
  uint8_t wasted;
  uint8_t history_count;
  uint8_t stride_run;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint16_t generation;
  uint16_t owner;
  uint8_t valid;
};

static_assert(sizeof(Stream) * STREAMS + sizeof(TrackEntry) * TRACK_SIZE <= 32768,
              "prefetcher metadata exceeds budget");

Stream streams[STREAMS];
TrackEntry tracked[TRACK_SIZE];

inline TrackEntry &track_slot(uint64_t line) {
  return tracked[line % TRACK_SIZE];
}

void feedback(uint16_t owner, uint16_t generation, bool useful) {
  if (owner >= STREAMS) return;
  Stream &s = streams[owner];
  if (!s.valid || s.generation != generation) return;

  if (static_cast<unsigned>(s.useful) + s.wasted >= 200) {
    s.useful = static_cast<uint8_t>(s.useful / 2);
    s.wasted = static_cast<uint8_t>(s.wasted / 2);
  }
  if (useful) {
    if (s.useful != 255) ++s.useful;
  } else {
    if (s.wasted != 255) ++s.wasted;
  }
}

void resolve(uint64_t line, bool useful) {
  TrackEntry &t = track_slot(line);
  if (!t.valid || t.line != line) return;
  feedback(t.owner, t.generation, useful);
  t.valid = 0;
}

Pattern *find_pattern(Stream &s, int16_t first, int16_t second) {
  for (int i = 0; i < PATTERNS_PER_STREAM; ++i) {
    Pattern &p = s.patterns[i];
    if (p.confidence != 0 && p.first == first && p.second == second)
      return &p;
  }
  return nullptr;
}

void train_pattern(Stream &s, int16_t first, int16_t second, int16_t next) {
  Pattern *p = find_pattern(s, first, second);
  if (p != nullptr) {
    if (p->next == next) {
      if (p->confidence < 3) ++p->confidence;
    } else {
      p->next = next;
      p->confidence = 1;
    }
    p->age = 0;
    return;
  }

  Pattern *victim = &s.patterns[0];
  for (int i = 0; i < PATTERNS_PER_STREAM; ++i) {
    Pattern &candidate = s.patterns[i];
    if (candidate.confidence == 0) {
      victim = &candidate;
      break;
    }
    if (candidate.age > victim->age) victim = &candidate;
  }
  victim->first = first;
  victim->second = second;
  victim->next = next;
  victim->confidence = 1;
  victim->age = 0;
}

int prediction_depth(const Stream &s) {
  const int samples = static_cast<int>(s.useful) + static_cast<int>(s.wasted);
  if (samples < 8) return 3;
  const int accuracy = 100 * static_cast<int>(s.useful) / samples;
  if (accuracy < 30) return 1;
  if (accuracy < 55) return 2;
  if (accuracy >= 85) return 4;
  return 3;
}

bool add_delta(uint64_t line, int delta, uint64_t &result) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    result = line + amount;
  } else if (delta < 0) {
    const uint64_t amount = static_cast<uint64_t>(-delta);
    if (line < amount) return false;
    result = line - amount;
  } else {
    return false;
  }
  return (result >> 6) == (line >> 6);
}

bool already_issued(uint64_t target, const uint64_t *issued, int count) {
  for (int i = 0; i < count; ++i)
    if (issued[i] == target) return true;
  return false;
}

bool issue_one(Stream &s, int owner, uint64_t target,
               uint64_t *issued, int &issued_count) {
  if (issued_count >= MAX_ISSUES || already_issued(target, issued, issued_count))
    return false;

  TrackEntry &t = track_slot(target);
  if (t.valid && t.line == target) return false;
  if (prefetch_line(target << 6, 1) == 0) return false;

  t.line = target;
  t.owner = static_cast<uint16_t>(owner);
  t.generation = s.generation;
  t.valid = 1;
  issued[issued_count++] = target;
  return true;
}

void issue_stride(Stream &s, int owner, uint64_t line, int depth,
                  uint64_t *issued, int &issued_count) {
  uint64_t target = line;
  for (int step = 1; step <= depth && issued_count < MAX_ISSUES; ++step) {
    if (!add_delta(target, s.last_delta, target)) break;
    issue_one(s, owner, target, issued, issued_count);
  }
}

void issue_pattern(Stream &s, int owner, uint64_t line, int depth,
                   uint64_t *issued, int &issued_count) {
  if (s.history_count < 2) return;
  int16_t first = s.d1;
  int16_t second = s.d2;
  uint64_t target = line;

  for (int step = 0; step < depth && issued_count < MAX_ISSUES; ++step) {
    Pattern *p = find_pattern(s, first, second);
    if (p == nullptr || p->confidence < 2) break;
    const int delta = p->next;
    if (delta == 0 || delta > MAX_DELTA || delta < -MAX_DELTA) break;
    if (!add_delta(target, delta, target)) break;
    issue_one(s, owner, target, issued, issued_count);
    first = second;
    second = static_cast<int16_t>(delta);
  }
}

bool get_delta(uint64_t current, uint64_t previous, int16_t &delta) {
  if (current >= previous) {
    const uint64_t distance = current - previous;
    if (distance == 0 || distance > MAX_DELTA) return false;
    delta = static_cast<int16_t>(distance);
  } else {
    const uint64_t distance = previous - current;
    if (distance == 0 || distance > MAX_DELTA) return false;
    delta = static_cast<int16_t>(-static_cast<int>(distance));
  }
  return true;
}
}  // namespace

void pf_init() {
  memset(streams, 0, sizeof(streams));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  if (useful_prefetch) resolve(line, true);

  const int index = static_cast<int>(ip % STREAMS);
  Stream &s = streams[index];
  if (!s.valid || s.tag != ip) {
    const uint16_t next_generation = static_cast<uint16_t>(s.generation + 1);
    memset(&s, 0, sizeof(s));
    s.tag = ip;
    s.generation = next_generation;
    s.valid = 1;
    s.last_line = line;
    return;
  }

  for (int i = 0; i < PATTERNS_PER_STREAM; ++i) {
    if (s.patterns[i].confidence != 0 && s.patterns[i].age < 255)
      ++s.patterns[i].age;
  }

  int16_t delta = 0;
  if (get_delta(line, s.last_line, delta)) {
    if (s.history_count >= 2)
      train_pattern(s, s.d1, s.d2, delta);

    if (s.history_count == 0) {
      s.d1 = 0;
      s.d2 = delta;
      s.history_count = 1;
    } else if (s.history_count == 1) {
      s.d1 = s.d2;
      s.d2 = delta;
      s.history_count = 2;
    } else {
      s.d1 = s.d2;
      s.d2 = delta;
    }

    if (delta == s.last_delta) {
      if (s.stride_run < 255) ++s.stride_run;
    } else {
      s.stride_run = 1;
    }
    s.last_delta = delta;
  } else {
    s.history_count = 0;
    s.d1 = 0;
    s.d2 = 0;
    s.stride_run = 0;
    s.last_delta = 0;
  }

  s.last_line = line;
  if (s.history_count == 0) return;

  uint64_t issued[MAX_ISSUES];
  int issued_count = 0;
  const int depth = prediction_depth(s);
  if (s.stride_run >= 2)
    issue_stride(s, index, line, depth, issued, issued_count);
  else
    issue_pattern(s, index, line, depth, issued, issued_count);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve(evicted_addr >> 6, false);
}