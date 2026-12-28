#include "pf_api.h"

#define MIN_CONTEXT_CONFIDENCE 2

namespace {
constexpr int NUM_SETS = 64;
constexpr int CONTEXTS_PER_SET = 4;
constexpr int VICTIMS_PER_SET = 4;
constexpr int HISTORY_LENGTH = 3;
constexpr uint64_t LATE_FILL_EVENT_THRESHOLD = 8;
constexpr uint64_t EARLY_SLACK_EVENT_THRESHOLD = 2;
constexpr uint64_t LATE_SLACK_EVENT_THRESHOLD = 16;

struct Context {
  uint64_t tags[HISTORY_LENGTH];
  uint64_t victim_line;
  uint64_t last_trained;
  uint16_t avg_issue_to_fill;
  uint16_t avg_fill_to_use;
  uint8_t confidence;
  uint8_t trigger_depth;
  uint8_t issue_samples;
  uint8_t use_samples;
  uint8_t valid;
};

struct Victim {
  uint64_t line;
  uint64_t issue_op;
  uint64_t fill_op;
  uint64_t stamp;
  uint8_t valid;
  uint8_t absent;
  uint8_t pending;
  uint8_t prefetched;
  uint8_t context_index;
};

struct SetHistory {
  uint64_t tags[HISTORY_LENGTH];
  uint8_t head;
  uint8_t count;
};

Context contexts[NUM_SETS][CONTEXTS_PER_SET];
Victim victims[NUM_SETS][VICTIMS_PER_SET];
SetHistory histories[NUM_SETS];
uint64_t operation_count;

bool get_recent_tags(int set, int depth, uint64_t *out) {
  const SetHistory &h = histories[set];
  if (depth < 1 || depth > HISTORY_LENGTH || h.count < depth)
    return false;
  int start = (static_cast<int>(h.head) - depth + HISTORY_LENGTH) % HISTORY_LENGTH;
  for (int i = 0; i < depth; ++i)
    out[i] = h.tags[(start + i) % HISTORY_LENGTH];
  return true;
}

void push_tag(int set, uint64_t tag) {
  SetHistory &h = histories[set];
  h.tags[h.head] = tag;
  h.head = static_cast<uint8_t>((h.head + 1) % HISTORY_LENGTH);
  if (h.count < HISTORY_LENGTH)
    ++h.count;
}

int find_victim(int set, uint64_t line) {
  for (int i = 0; i < VICTIMS_PER_SET; ++i)
    if (victims[set][i].valid && victims[set][i].line == line)
      return i;
  return -1;
}

void adjust_depth(Context &c, bool earlier) {
  if (earlier) {
    if (c.trigger_depth > 1)
      --c.trigger_depth;
  } else if (c.trigger_depth < HISTORY_LENGTH) {
    ++c.trigger_depth;
  }
}

void learn_return(int set, uint64_t victim_line) {
  uint64_t sequence[HISTORY_LENGTH];
  if (!get_recent_tags(set, HISTORY_LENGTH, sequence))
    return;

  int match = -1;
  for (int i = 0; i < CONTEXTS_PER_SET; ++i) {
    Context &c = contexts[set][i];
    if (c.valid && c.tags[0] == sequence[0] &&
        c.tags[1] == sequence[1] && c.tags[2] == sequence[2]) {
      match = i;
      break;
    }
  }

  if (match < 0) {
    int choice = -1;
    for (int i = 0; i < CONTEXTS_PER_SET; ++i) {
      if (!contexts[set][i].valid) {
        choice = i;
        break;
      }
      if (choice < 0 || contexts[set][i].confidence < contexts[set][choice].confidence ||
          (contexts[set][i].confidence == contexts[set][choice].confidence &&
           contexts[set][i].last_trained < contexts[set][choice].last_trained))
        choice = i;
    }
    match = choice;
    Context &c = contexts[set][match];
    std::memset(&c, 0, sizeof(c));
    for (int i = 0; i < HISTORY_LENGTH; ++i)
      c.tags[i] = sequence[i];
    c.victim_line = victim_line;
    c.confidence = 1;
    c.trigger_depth = HISTORY_LENGTH;
    c.valid = 1;
  } else {
    Context &c = contexts[set][match];
    if (c.victim_line == victim_line) {
      if (c.confidence < 15)
        ++c.confidence;
    } else if (c.confidence > 0) {
      --c.confidence;
      if (c.confidence == 0) {
        c.victim_line = victim_line;
        c.confidence = 1;
        c.trigger_depth = HISTORY_LENGTH;
        c.avg_issue_to_fill = 0;
        c.avg_fill_to_use = 0;
        c.issue_samples = 0;
        c.use_samples = 0;
      }
    }
  }
  contexts[set][match].last_trained = operation_count;
}

void update_average(uint16_t &average, uint8_t &samples, uint64_t value) {
  if (value > 65535)
    value = 65535;
  if (samples == 0)
    average = static_cast<uint16_t>(value);
  else
    average = static_cast<uint16_t>((static_cast<uint32_t>(average) * 3u +
                                     static_cast<uint32_t>(value)) / 4u);
  if (samples < 255)
    ++samples;
}

void remember_eviction(uint64_t line) {
  if (line == 0)
    return; // The interface uses zero to mean that no line was evicted.
  int set = static_cast<int>(line & (NUM_SETS - 1));
  int index = find_victim(set, line);
  if (index < 0) {
    for (int i = 0; i < VICTIMS_PER_SET; ++i) {
      if (!victims[set][i].valid) {
        index = i;
        break;
      }
    }
  }
  if (index < 0) {
    index = 0;
    for (int i = 1; i < VICTIMS_PER_SET; ++i) {
      bool candidate_pending = victims[set][i].pending != 0;
      bool chosen_pending = victims[set][index].pending != 0;
      if ((chosen_pending && !candidate_pending) ||
          (chosen_pending == candidate_pending &&
           victims[set][i].stamp < victims[set][index].stamp))
        index = i;
    }
  }
  Victim &v = victims[set][index];
  std::memset(&v, 0, sizeof(v));
  v.line = line;
  v.valid = 1;
  v.absent = 1;
  v.stamp = operation_count;
}
} // namespace

void pf_init() {
  std::memset(contexts, 0, sizeof(contexts));
  std::memset(victims, 0, sizeof(victims));
  std::memset(histories, 0, sizeof(histories));
  operation_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++operation_count;

  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & (NUM_SETS - 1));
  const uint64_t tag = line >> 6;
  const int victim_index = find_victim(set, line);

  if (victim_index >= 0) {
    Victim &v = victims[set][victim_index];
    if (!cache_hit && v.absent) {
      learn_return(set, line);
      if (v.pending && v.context_index < CONTEXTS_PER_SET) {
        Context &c = contexts[set][v.context_index];
        if (c.valid && c.victim_line == line)
          adjust_depth(c, true);
      }
      v.absent = 0;
    }
    if (useful_prefetch && v.prefetched) {
      const uint64_t slack = operation_count >= v.fill_op ? operation_count - v.fill_op : 0;
      if (v.context_index < CONTEXTS_PER_SET) {
        Context &c = contexts[set][v.context_index];
        if (c.valid && c.victim_line == line) {
          update_average(c.avg_fill_to_use, c.use_samples, slack);
          if (slack <= EARLY_SLACK_EVENT_THRESHOLD)
            adjust_depth(c, true);
          else if (slack >= LATE_SLACK_EVENT_THRESHOLD)
            adjust_depth(c, false);
        }
      }
      v.prefetched = 0;
    }
    if (cache_hit)
      v.absent = 0;
    v.stamp = operation_count;
  }

  // Compare the recent per-set demand sequence against learned victim-return contexts.
  uint64_t recent[HISTORY_LENGTH];
  for (int i = 0; i < CONTEXTS_PER_SET; ++i) {
    Context &c = contexts[set][i];
    if (!c.valid || c.confidence < MIN_CONTEXT_CONFIDENCE)
      continue;
    const int depth = c.trigger_depth;
    if (!get_recent_tags(set, depth, recent))
      continue;
    bool matches = true;
    for (int j = 0; j < depth; ++j) {
      if (recent[j] != c.tags[j]) {
        matches = false;
        break;
      }
    }
    if (!matches)
      continue;

    const int target_index = find_victim(set, c.victim_line);
    if (target_index < 0)
      continue;
    Victim &target = victims[set][target_index];
    if (!target.absent || target.pending)
      continue;
    if (prefetch_line(target.line << 6, 1) != 0) {
      target.pending = 1;
      target.issue_op = operation_count;
      target.context_index = static_cast<uint8_t>(i);
      target.stamp = operation_count;
    }
  }

  push_tag(set, tag);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const int line_set = static_cast<int>(line & (NUM_SETS - 1));
  const int index = find_victim(line_set, line);
  if (index >= 0) {
    Victim &v = victims[line_set][index];
    if (v.pending) {
      const uint64_t latency = operation_count >= v.issue_op ? operation_count - v.issue_op : 0;
      if (v.context_index < CONTEXTS_PER_SET) {
        Context &c = contexts[line_set][v.context_index];
        if (c.valid && c.victim_line == line) {
          update_average(c.avg_issue_to_fill, c.issue_samples, latency);
          if (latency >= LATE_FILL_EVENT_THRESHOLD)
            adjust_depth(c, true);
        }
      }
    }
    v.pending = 0;
    v.absent = 0;
    v.prefetched = prefetch != 0;
    v.fill_op = operation_count;
    v.stamp = operation_count;
  }
  if (evicted_addr != 0)
    remember_eviction(evicted_addr >> 6);
}