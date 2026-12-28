#include "pf_api.h"

#define BURST_CAPTURE 8

namespace {
constexpr int SIG_ENTRIES = 128;
constexpr int CANDIDATES = 6;
constexpr int PENDING_ENTRIES = 256;
constexpr uint64_t WINDOW_MASK = (uint64_t(1) << 36) - 1;
constexpr uint64_t ISSUE_COOLDOWN = 48;

struct Candidate {
  uint64_t line;
  uint64_t last_issue;
  uint8_t support;
  uint8_t good;
  uint8_t late;
  uint8_t bad;
  bool valid;
};

struct Signature {
  uint32_t tag;
  uint64_t last_trigger;
  uint32_t seen;
  uint8_t budget;
  bool valid;
  Candidate candidates[CANDIDATES];
};

struct Pending {
  uint64_t line;
  uint32_t tag;
  uint8_t sig_index;
  uint8_t candidate_index;
  bool valid;
  bool filled;
};

struct Capture {
  uint32_t tag;
  uint8_t sig_index;
  uint8_t remaining;
  uint8_t count;
  uint64_t seen_lines[BURST_CAPTURE];
  bool active;
};

Signature signatures[SIG_ENTRIES];
Pending pending[PENDING_ENTRIES];
Capture capture;
uint64_t event_window;
uint8_t window_count;
uint64_t demand_count;
uint32_t pending_cursor;

uint32_t mix_signature(uint64_t x) {
  x ^= x >> 17;
  x *= 0xed5ad4bbU;
  x ^= x >> 11;
  x *= 0xac4c1b51U;
  x ^= x >> 15;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) return i;
  return -1;
}

Candidate *get_candidate(uint8_t si, uint8_t ci, uint32_t tag) {
  if (si >= SIG_ENTRIES || ci >= CANDIDATES) return nullptr;
  Signature &s = signatures[si];
  if (!s.valid || s.tag != tag) return nullptr;
  Candidate &c = s.candidates[ci];
  return c.valid ? &c : nullptr;
}

void record_outcome(const Pending &p, int outcome) {
  Candidate *c = get_candidate(p.sig_index, p.candidate_index, p.tag);
  if (c == nullptr) return;
  Signature &s = signatures[p.sig_index];
  if (outcome > 0) {
    if (c->good < 15) ++c->good;
    if (s.budget < 3) ++s.budget;
  } else if (outcome < 0) {
    if (outcome == -1) {
      if (c->late < 15) ++c->late;
    } else {
      if (c->bad < 15) ++c->bad;
    }
    if (s.budget > 1) --s.budget;
  }
}

int find_or_add_candidate(Signature &s, uint64_t line) {
  int weakest = 0;
  int weakest_score = 0x7fffffff;
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &c = s.candidates[i];
    if (c.valid && c.line == line) return i;
    if (!c.valid) return i;
    int score = int(c.support) * 4 + int(c.good) * 5 -
                int(c.late) * 3 - int(c.bad) * 4;
    if (score < weakest_score) {
      weakest_score = score;
      weakest = i;
    }
  }
  Candidate &c = s.candidates[weakest];
  if (c.support > 2 && weakest_score > 0) return -1;
  memset(&c, 0, sizeof(c));
  c.line = line;
  c.valid = true;
  return weakest;
}

void capture_demand(uint64_t line, bool miss) {
  if (!capture.active) return;
  Signature &s = signatures[capture.sig_index];
  if (s.valid && s.tag == capture.tag && miss) {
    bool repeated = false;
    for (int i = 0; i < capture.count; ++i)
      if (capture.seen_lines[i] == line) repeated = true;
    if (!repeated && capture.count < BURST_CAPTURE) {
      capture.seen_lines[capture.count++] = line;
      int ci = find_or_add_candidate(s, line);
      if (ci >= 0 && s.candidates[ci].support < 15)
        ++s.candidates[ci].support;
    }
  }
  if (capture.remaining > 0) --capture.remaining;
  if (capture.remaining == 0) capture.active = false;
}

void issue_candidates(uint8_t si, uint32_t tag, uint64_t current_line) {
  Signature &s = signatures[si];
  int budget = s.budget;
  bool selected[CANDIDATES] = {};
  for (int n = 0; n < budget; ++n) {
    int best = -1;
    int best_score = -100000;
    for (int i = 0; i < CANDIDATES; ++i) {
      Candidate &c = s.candidates[i];
      if (!c.valid || selected[i] || c.line == current_line) continue;
      if (c.support < 2) continue;
      if (c.good == 0 && c.support < 4) continue;
      if (c.good <= c.bad && c.good != 0) continue;
      if (demand_count - c.last_issue < ISSUE_COOLDOWN && c.last_issue != 0)
        continue;
      if (find_pending(c.line) >= 0) continue;
      int score = int(c.good) * 8 + int(c.support) * 2 -
                  int(c.late) * 4 - int(c.bad) * 5;
      if (score > best_score) {
        best_score = score;
        best = i;
      }
    }
    if (best < 0) break;
    Candidate &c = s.candidates[best];
    selected[best] = true;
    int fill_l1 = (c.good >= 2 && c.bad * 2 <= c.good) ? 1 : 0;
    if (prefetch_line(c.line << 6, fill_l1) == 0) break;
    c.last_issue = demand_count;
    int pi = int(pending_cursor++ % PENDING_ENTRIES);
    pending[pi].line = c.line;
    pending[pi].tag = tag;
    pending[pi].sig_index = si;
    pending[pi].candidate_index = static_cast<uint8_t>(best);
    pending[pi].valid = true;
    pending[pi].filled = false;
  }
}
}

void pf_init() {
  memset(signatures, 0, sizeof(signatures));
  memset(pending, 0, sizeof(pending));
  memset(&capture, 0, sizeof(capture));
  event_window = 0;
  window_count = 0;
  demand_count = 0;
  pending_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++demand_count;
  const uint64_t line = addr >> 6;
  const bool miss = (cache_hit == 0);

  int pi = find_pending(line);
  if (pi >= 0) {
    if (useful_prefetch) record_outcome(pending[pi], 1);
    else if (miss) record_outcome(pending[pi], -1);
    pending[pi].valid = false;
  }

  capture_demand(line, miss);

  uint64_t h = ip ^ (ip >> 13) ^ (ip >> 27);
  h *= 0x9e3779b97f4a7c15ULL;
  uint8_t pc_class = static_cast<uint8_t>((h ^ (h >> 32)) & 31);
  uint8_t event = static_cast<uint8_t>(pc_class | (miss ? 32 : 0));
  event_window = ((event_window << 6) | event) & WINDOW_MASK;
  if (window_count < 6) ++window_count;
  if (window_count < 6) return;

  int misses = 0;
  for (int i = 0; i < 6; ++i)
    misses += int((event_window >> (i * 6 + 5)) & 1);
  if (misses < 2) return;

  uint32_t tag = mix_signature(event_window);
  uint8_t si = static_cast<uint8_t>(tag % SIG_ENTRIES);
  Signature &s = signatures[si];
  if (!s.valid || s.tag != tag) {
    memset(&s, 0, sizeof(s));
    s.valid = true;
    s.tag = tag;
    s.budget = 1;
  }
  if (s.seen < 255) ++s.seen;

  if (s.seen >= 2 && (s.last_trigger == 0 ||
                      demand_count - s.last_trigger >= BURST_CAPTURE)) {
    issue_candidates(si, tag, line);
    s.last_trigger = demand_count;
    capture.active = true;
    capture.tag = tag;
    capture.sig_index = si;
    capture.remaining = BURST_CAPTURE;
    capture.count = 0;
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  if (prefetch) {
    int p = find_pending(line);
    if (p >= 0) pending[p].filled = true;
  }
  if (evicted_addr != 0) {
    int p = find_pending(evicted_addr >> 6);
    if (p >= 0 && pending[p].filled) {
      record_outcome(pending[p], -2);
      pending[p].valid = false;
    }
  }
}