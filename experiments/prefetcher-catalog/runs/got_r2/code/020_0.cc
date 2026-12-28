#include "pf_api.h"

namespace {
constexpr int STREAMS = 256;
constexpr int TRANSITIONS = 512;
constexpr int TRACKED = 1024;
constexpr int MAX_DELTA = 256;

struct StreamEntry {
  uint64_t tag;
  uint64_t last_line;
  int16_t older_delta;
  int16_t last_delta;
  uint8_t generation;
  uint8_t valid;
  uint8_t delta_count;
  uint8_t useful;
  uint8_t wasted;
};

struct TransitionEntry {
  uint64_t key;
  int16_t next_delta;
  uint8_t confidence;
  uint8_t valid;
};

struct TrackEntry {
  uint64_t line;
  uint8_t owner;
  uint8_t generation;
  uint8_t valid;
};

static_assert(sizeof(StreamEntry) * STREAMS +
                  sizeof(TransitionEntry) * TRANSITIONS +
                  sizeof(TrackEntry) * TRACKED <= 32768,
              "prefetcher metadata exceeds budget");

StreamEntry streams[STREAMS];
TransitionEntry transitions[TRANSITIONS];
TrackEntry tracked[TRACKED];

inline uint64_t mix64(uint64_t x) {
  x ^= x >> 30;
  x *= UINT64_C(0xbf58476d1ce4e5b9);
  x ^= x >> 27;
  x *= UINT64_C(0x94d049bb133111eb);
  x ^= x >> 31;
  return x;
}

inline uint64_t context_key(uint64_t ip, int16_t older, int16_t last) {
  const uint64_t deltas = (static_cast<uint64_t>(static_cast<uint16_t>(older)) << 16) |
                          static_cast<uint16_t>(last);
  return mix64(ip ^ mix64(deltas + UINT64_C(0x9e3779b97f4a7c15)));
}

inline TransitionEntry &transition_slot(uint64_t key) {
  return transitions[key % TRANSITIONS];
}

TransitionEntry *find_transition(uint64_t key) {
  TransitionEntry &entry = transition_slot(key);
  return entry.valid && entry.key == key ? &entry : nullptr;
}

void train_transition(uint64_t key, int16_t observed) {
  TransitionEntry &entry = transition_slot(key);
  if (!entry.valid || entry.key != key) {
    entry.key = key;
    entry.next_delta = observed;
    entry.confidence = 1;
    entry.valid = 1;
    return;
  }
  if (entry.next_delta == observed) {
    if (entry.confidence < 7) ++entry.confidence;
  } else if (entry.confidence > 1) {
    --entry.confidence;
  } else {
    entry.next_delta = observed;
    entry.confidence = 1;
  }
}

inline TrackEntry &track_slot(uint64_t line) {
  return tracked[line % TRACKED];
}

bool is_tracked(uint64_t line) {
  const TrackEntry &entry = track_slot(line);
  return entry.valid && entry.line == line;
}

void update_feedback(uint8_t owner, uint8_t generation, bool useful) {
  if (owner >= STREAMS) return;
  StreamEntry &stream = streams[owner];
  if (!stream.valid || stream.generation != generation) return;
  if (stream.useful >= 200 || stream.wasted >= 200) {
    stream.useful = static_cast<uint8_t>(stream.useful / 2);
    stream.wasted = static_cast<uint8_t>(stream.wasted / 2);
  }
  if (useful) {
    if (stream.useful != 255) ++stream.useful;
  } else {
    if (stream.wasted != 255) ++stream.wasted;
  }
}

void resolve_line(uint64_t line, int result) {
  TrackEntry &entry = track_slot(line);
  if (!entry.valid || entry.line != line) return;
  if (result >= 0) update_feedback(entry.owner, entry.generation, result != 0);
  entry.valid = 0;
}

int lookahead(const StreamEntry &stream) {
  const int total = static_cast<int>(stream.useful) + stream.wasted;
  if (total < 4) return 2;
  const int accuracy = 100 * static_cast<int>(stream.useful) / total;
  if (accuracy < 30) return 1;
  if (accuracy < 55) return 2;
  return 3;
}

bool add_delta(uint64_t line, int16_t delta, uint64_t &target) {
  if (delta > 0) {
    const uint64_t amount = static_cast<uint16_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
  } else {
    const uint64_t amount = static_cast<uint64_t>(-static_cast<int32_t>(delta));
    if (line < amount) return false;
    target = line - amount;
  }
  return target <= (UINT64_MAX >> 6);
}

bool issue(uint64_t target, int owner, const StreamEntry &stream,
           int fill_l1, int &issued) {
  if (issued >= 4 || is_tracked(target)) return false;
  if (prefetch_line(target << 6, fill_l1) == 0) return false;
  TrackEntry &entry = track_slot(target);
  entry.line = target;
  entry.owner = static_cast<uint8_t>(owner);
  entry.generation = stream.generation;
  entry.valid = 1;
  ++issued;
  return true;
}

void predict_sequence(StreamEntry &stream, int owner, uint64_t ip,
                      uint64_t current_line, int &issued) {
  if (stream.delta_count < 2) return;
  int degree = lookahead(stream);
  int16_t older = stream.older_delta;
  int16_t last = stream.last_delta;
  uint64_t predicted_line = current_line;

  for (int depth = 1; depth <= degree && issued < 4; ++depth) {
    TransitionEntry *entry = find_transition(context_key(ip, older, last));
    if (!entry || entry->confidence < (depth == 1 ? 2 : 3)) break;

    uint64_t target;
    if (!add_delta(predicted_line, entry->next_delta, target)) break;
    const bool accepted = issue(target, owner, stream, depth == 1 ? 1 : 0, issued);
    if (accepted) predicted_line = target;
    else if (is_tracked(target)) predicted_line = target;
    else break;

    older = last;
    last = entry->next_delta;
  }
}

bool get_delta(uint64_t current, uint64_t previous, int16_t &delta) {
  if (current > previous) {
    const uint64_t amount = current - previous;
    if (amount == 0 || amount > MAX_DELTA) return false;
    delta = static_cast<int16_t>(amount);
  } else {
    const uint64_t amount = previous - current;
    if (amount == 0 || amount > MAX_DELTA) return false;
    delta = static_cast<int16_t>(-static_cast<int32_t>(amount));
  }
  return true;
}
}  // namespace

void pf_init() {
  memset(streams, 0, sizeof(streams));
  memset(transitions, 0, sizeof(transitions));
  memset(tracked, 0, sizeof(tracked));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  const uint64_t line = addr >> 6;

  if (is_tracked(line)) resolve_line(line, useful_prefetch ? 1 : -1);

  const int index = static_cast<int>(ip % STREAMS);
  StreamEntry &stream = streams[index];
  if (!stream.valid || stream.tag != ip) {
    const uint8_t next_generation = static_cast<uint8_t>(stream.generation + 1);
    memset(&stream, 0, sizeof(stream));
    stream.tag = ip;
    stream.generation = next_generation;
    stream.valid = 1;
    stream.last_line = line;
    return;
  }

  int16_t observed_delta = 0;
  if (!get_delta(line, stream.last_line, observed_delta)) {
    stream.delta_count = 0;
    stream.older_delta = 0;
    stream.last_delta = 0;
    stream.last_line = line;
    return;
  }

  if (stream.delta_count >= 2) {
    train_transition(context_key(ip, stream.older_delta, stream.last_delta),
                     observed_delta);
  }
  if (stream.delta_count == 0) {
    stream.last_delta = observed_delta;
    stream.delta_count = 1;
  } else {
    stream.older_delta = stream.last_delta;
    stream.last_delta = observed_delta;
    if (stream.delta_count < 2) ++stream.delta_count;
  }
  stream.last_line = line;

  int issued = 0;
  predict_sequence(stream, index, ip, line, issued);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  if (evicted_addr != 0) resolve_line(evicted_addr >> 6, 0);
}