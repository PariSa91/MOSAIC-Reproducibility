#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int CANDIDATES_PER_SET = 12;
static const int LOCAL_LOOKAHEAD = 5;
static const int LATE_GRACE = 3;
static const int L2_COOLDOWN = 8;

struct Candidate {
  uint64_t line;
  uint64_t last_touch;
  uint64_t l2_block_until;
  uint32_t interval;
  uint8_t confidence;
  bool valid;
  bool present;
  bool outstanding;
  bool prefetched_unused;
};

Candidate candidates[NUM_SETS][CANDIDATES_PER_SET];
uint64_t set_clock[NUM_SETS];

Candidate *find_candidate(int set, uint64_t line) {
  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    Candidate &c = candidates[set][i];
    if (c.valid && c.line == line)
      return &c;
  }
  return nullptr;
}

Candidate *allocate_candidate(int set, uint64_t line, uint64_t now) {
  Candidate *choice = nullptr;
  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    Candidate &c = candidates[set][i];
    if (!c.valid) {
      choice = &c;
      break;
    }
    if (!choice || (!c.present && choice->present) ||
        (c.present == choice->present && c.confidence < choice->confidence) ||
        (c.present == choice->present && c.confidence == choice->confidence &&
         c.last_touch < choice->last_touch))
      choice = &c;
  }

  *choice = Candidate{};
  choice->valid = true;
  choice->line = line;
  choice->last_touch = now;
  choice->present = true;
  return choice;
}

void reward(Candidate &c) {
  if (c.confidence < 7)
    ++c.confidence;
}

void penalize_unused_prefetch(Candidate &c) {
  if (c.confidence > 1)
    c.confidence -= 2;
  else
    c.confidence = 0;
}

void record_eviction(uint64_t evicted_addr) {
  if (evicted_addr == 0)
    return;
  uint64_t line = evicted_addr >> 6;
  int set = static_cast<int>(line & (NUM_SETS - 1));
  Candidate *c = find_candidate(set, line);
  if (!c)
    return;
  c->present = false;
  c->outstanding = false;
  if (c->prefetched_unused) {
    penalize_unused_prefetch(*c);
    c->prefetched_unused = false;
  }
}

int64_t time_until(uint64_t due, uint64_t now) {
  if (due >= now)
    return static_cast<int64_t>(due - now);
  return -static_cast<int64_t>(now - due);
}
} // namespace

void pf_init() {
  memset(candidates, 0, sizeof(candidates));
  memset(set_clock, 0, sizeof(set_clock));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;

  uint64_t line = addr >> 6;
  int set = static_cast<int>(line & (NUM_SETS - 1));
  uint64_t now = ++set_clock[set];

  Candidate *current = find_candidate(set, line);
  if (!current) {
    current = allocate_candidate(set, line, now);
  } else {
    // A return after eviction is the recurrence signal. Ordinary accesses
    // while the line remains resident do not inflate its recurrence count.
    if (!current->present && current->last_touch < now) {
      uint64_t delta = now - current->last_touch;
      if (delta > 0) {
        if (current->interval == 0) {
          current->interval = static_cast<uint32_t>(std::min<uint64_t>(delta, UINT32_MAX));
        } else {
          uint64_t estimate = (static_cast<uint64_t>(current->interval) * 3 + delta + 2) / 4;
          current->interval = static_cast<uint32_t>(std::min<uint64_t>(estimate, UINT32_MAX));
        }
        reward(*current);
      }
    }
    current->last_touch = now;
    current->present = true;
  }

  current->last_touch = now;
  current->present = true;
  current->l2_block_until = 0;
  if (cache_hit)
    current->outstanding = false;
  if (useful_prefetch) {
    reward(*current);
    current->prefetched_unused = false;
    current->outstanding = false;
  }

  Candidate *best = nullptr;
  int64_t best_remaining = 0;
  int best_score = -0x7fffffff;
  for (int i = 0; i < CANDIDATES_PER_SET; ++i) {
    Candidate &c = candidates[set][i];
    if (!c.valid || c.present || c.outstanding || c.confidence < 2 || c.interval == 0)
      continue;

    uint64_t due = c.last_touch + static_cast<uint64_t>(c.interval);
    int64_t remaining = time_until(due, now);
    if (remaining > LOCAL_LOOKAHEAD || remaining < -LATE_GRACE)
      continue;

    int distance = static_cast<int>(remaining < 0 ? -remaining : remaining);
    int score = static_cast<int>(c.confidence) * 8 - distance;
    if (score > best_score) {
      best = &c;
      best_remaining = remaining;
      best_score = score;
    }
  }

  if (!best)
    return;

  bool near_and_strong = best->confidence >= 3 && best_remaining <= 2;
  if (near_and_strong) {
    if (prefetch_line(best->line << 6, 1) != 0)
      best->outstanding = true;
  } else if (now >= best->l2_block_until) {
    if (prefetch_line(best->line << 6, 0) != 0)
      best->l2_block_until = now + L2_COOLDOWN;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  record_eviction(evicted_addr);

  uint64_t line = addr >> 6;
  int line_set = static_cast<int>(line & (NUM_SETS - 1));
  Candidate *c = find_candidate(line_set, line);
  if (!c)
    return;

  c->present = true;
  c->outstanding = false;
  c->l2_block_until = 0;
  c->prefetched_unused = (prefetch != 0);
}