#include "pf_api.h"

namespace {
constexpr int SETS = 64;
constexpr int WAYS = 4;
constexpr int CONTEXTS = SETS * WAYS;
constexpr int CANDIDATES = 3;
constexpr int REQUESTS = 128;
#define SUPPORT_THRESHOLD 3

struct Candidate {
  uint64_t line;
  uint32_t last_request;
  uint8_t support;
  uint8_t useful;
  uint8_t unused;
  uint8_t attempts;
  bool valid;
};

struct Context {
  uint64_t first_pc;
  uint64_t second_pc;
  uint32_t last_touch;
  bool valid;
  Candidate candidate[CANDIDATES];
};

struct Request {
  uint64_t line;
  uint32_t issued_at;
  uint16_t context_index;
  uint8_t candidate_index;
  bool valid;
  bool feedback;
};

Context contexts[CONTEXTS];
Request requests[REQUESTS];
uint32_t load_clock;
uint64_t older_pc;
uint64_t newer_pc;
uint8_t history_count;

uint8_t increment_sat(uint8_t value, uint8_t maximum) {
  return value < maximum ? static_cast<uint8_t>(value + 1) : value;
}

uint64_t mix_pc(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

int context_bucket(uint64_t first, uint64_t second) {
  uint64_t h = mix_pc(first ^ 0x9e3779b97f4a7c15ULL);
  h ^= mix_pc(second + 0x517cc1b727220a95ULL);
  return static_cast<int>(h & (SETS - 1));
}

int find_context(uint64_t first, uint64_t second, bool create) {
  int base = context_bucket(first, second) * WAYS;
  int invalid = -1;
  int oldest = base;
  uint32_t greatest_age = 0;
  for (int w = 0; w < WAYS; ++w) {
    int i = base + w;
    Context &c = contexts[i];
    if (c.valid && c.first_pc == first && c.second_pc == second) {
      c.last_touch = load_clock;
      return i;
    }
    if (!c.valid) {
      if (invalid < 0) invalid = i;
    } else {
      uint32_t age = load_clock - c.last_touch;
      if (age >= greatest_age) {
        greatest_age = age;
        oldest = i;
      }
    }
  }
  if (!create) return -1;
  int chosen = invalid >= 0 ? invalid : oldest;
  Context &c = contexts[chosen];
  memset(&c, 0, sizeof(c));
  c.valid = true;
  c.first_pc = first;
  c.second_pc = second;
  c.last_touch = load_clock;
  return chosen;
}

int find_candidate(Context &c, uint64_t line) {
  for (int i = 0; i < CANDIDATES; ++i)
    if (c.candidate[i].valid && c.candidate[i].line == line) return i;
  return -1;
}

void train_context(uint64_t first, uint64_t second, uint64_t line) {
  int ci = find_context(first, second, true);
  Context &c = contexts[ci];
  int k = find_candidate(c, line);
  if (k >= 0) {
    c.candidate[k].support = increment_sat(c.candidate[k].support, 15);
    return;
  }

  int chosen = -1;
  for (int i = 0; i < CANDIDATES; ++i) {
    if (!c.candidate[i].valid) {
      chosen = i;
      break;
    }
  }
  if (chosen < 0) {
    int weakest = 0;
    int weakest_score = 100000;
    for (int i = 0; i < CANDIDATES; ++i) {
      const Candidate &q = c.candidate[i];
      int score = 4 * q.support + 3 * q.useful - 2 * q.unused;
      if (score < weakest_score) {
        weakest_score = score;
        weakest = i;
      }
    }
    chosen = weakest;
  }
  Candidate &q = c.candidate[chosen];
  memset(&q, 0, sizeof(q));
  q.valid = true;
  q.line = line;
  q.support = 1;
}

void penalize_request(const Request &r) {
  if (!r.feedback || r.context_index >= CONTEXTS || r.candidate_index >= CANDIDATES)
    return;
  Context &c = contexts[r.context_index];
  if (!c.valid) return;
  Candidate &q = c.candidate[r.candidate_index];
  if (q.valid && q.line == r.line)
    q.unused = increment_sat(q.unused, 15);
}

void expire_requests() {
  for (int i = 0; i < REQUESTS; ++i) {
    Request &r = requests[i];
    if (r.valid && static_cast<uint32_t>(load_clock - r.issued_at) >= 512) {
      penalize_request(r);
      r.valid = false;
    }
  }
}

bool line_is_tracked(uint64_t line) {
  for (int i = 0; i < REQUESTS; ++i)
    if (requests[i].valid && requests[i].line == line) return true;
  return false;
}

int request_slot() {
  int free_slot = -1;
  int oldest = 0;
  uint32_t greatest_age = 0;
  for (int i = 0; i < REQUESTS; ++i) {
    if (!requests[i].valid) {
      free_slot = i;
      break;
    }
    uint32_t age = load_clock - requests[i].issued_at;
    if (age >= greatest_age) {
      greatest_age = age;
      oldest = i;
    }
  }
  if (free_slot >= 0) return free_slot;
  penalize_request(requests[oldest]);
  requests[oldest].valid = false;
  return oldest;
}

void record_useful_line(uint64_t line) {
  for (int i = 0; i < REQUESTS; ++i) {
    Request &r = requests[i];
    if (!r.valid || !r.feedback || r.line != line) continue;
    if (r.context_index < CONTEXTS && r.candidate_index < CANDIDATES) {
      Context &c = contexts[r.context_index];
      if (c.valid) {
        Candidate &q = c.candidate[r.candidate_index];
        if (q.valid && q.line == line)
          q.useful = increment_sat(q.useful, 15);
      }
    }
    r.valid = false;
    return;
  }
}

void issue_from_context(int context_index, uint64_t current_line) {
  if (context_index < 0) return;
  Context &c = contexts[context_index];
  int best = -1;
  int best_score = -100000;
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &q = c.candidate[i];
    if (!q.valid || q.support < SUPPORT_THRESHOLD || q.line == current_line)
      continue;
    if (q.attempts != 0 && (q.useful == 0 || q.unused >= q.useful))
      continue;
    if (static_cast<uint32_t>(load_clock - q.last_request) < 24 && q.attempts != 0)
      continue;
    if (line_is_tracked(q.line)) continue;
    int score = 4 * q.support + 3 * q.useful - 2 * q.unused;
    if (score > best_score) {
      best_score = score;
      best = i;
    }
  }
  if (best < 0) return;

  Candidate &q = c.candidate[best];
  bool first_trial = (q.attempts == 0);
  int fill_l1 = first_trial || q.support >= 5 || q.useful >= 2;
  if (prefetch_line(q.line << 6, fill_l1) == 0) return;

  q.attempts = increment_sat(q.attempts, 15);
  q.last_request = load_clock;
  int slot = request_slot();
  Request &r = requests[slot];
  r.line = q.line;
  r.issued_at = load_clock;
  r.context_index = static_cast<uint16_t>(context_index);
  r.candidate_index = static_cast<uint8_t>(best);
  r.feedback = (fill_l1 != 0);
  r.valid = true;
}

void advance_history(uint64_t ip) {
  if (history_count == 0) {
    newer_pc = ip;
    history_count = 1;
  } else if (ip != newer_pc) {
    older_pc = newer_pc;
    newer_pc = ip;
    if (history_count < 2) history_count = 2;
  }
}
} // namespace

void pf_init() {
  memset(contexts, 0, sizeof(contexts));
  memset(requests, 0, sizeof(requests));
  load_clock = 0;
  older_pc = 0;
  newer_pc = 0;
  history_count = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++load_clock;
  expire_requests();
  uint64_t line = addr >> 6;
  if (useful_prefetch) record_useful_line(line);

  // Train the context formed by the two preceding non-repeating load PCs.
  if (history_count >= 2)
    train_context(older_pc, newer_pc, line);

  // The updated context predicts the line of a subsequent load, giving the
  // learned successor a lead of at least one load event.
  advance_history(ip);
  if (history_count >= 2) {
    int ci = find_context(older_pc, newer_pc, true);
    issue_from_context(ci, line);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  (void)evicted_addr;
}