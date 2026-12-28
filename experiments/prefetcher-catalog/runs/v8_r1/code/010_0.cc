#include "pf_api.h"

namespace {
static const int MIN_DISTINCT_PAGES = 3;
static const int CONTEXTS = 512;
static const int CANDIDATES_PER_CONTEXT = 4;
static const int PAGE_TRACKERS = 128;
static const int PENDING_ENTRIES = 256;

struct Candidate {
  uint64_t pages[4];
  uint8_t target_offset;
  uint8_t page_count;
  uint8_t page_pos;
  uint16_t support;
  uint16_t trials;
  uint16_t timely_uses;
  uint16_t late_uses;
  uint16_t unused_evictions;
  uint16_t avg_latency;
  bool valid;
};

struct ContextEntry {
  Candidate candidate[CANDIDATES_PER_CONTEXT];
};

struct PageState {
  uint64_t page;
  uint64_t seen_offsets;
  uint64_t issued_offsets;
  bool valid;
};

struct Pending {
  uint64_t line;
  uint64_t issue_clock;
  uint64_t fill_clock;
  uint16_t context;
  uint8_t target_offset;
  bool valid;
  bool filled;
};

ContextEntry contexts[CONTEXTS];
PageState page_states[PAGE_TRACKERS];
Pending pending[PENDING_ENTRIES];
uint16_t activity_context;
uint64_t event_clock;
uint32_t pending_cursor;

uint32_t page_hash(uint64_t page) {
  uint64_t h = page ^ (page >> 13) ^ (page >> 29);
  return static_cast<uint32_t>(h % PAGE_TRACKERS);
}

int find_candidate(uint16_t context, int target) {
  ContextEntry &entry = contexts[context & (CONTEXTS - 1)];
  for (int i = 0; i < CANDIDATES_PER_CONTEXT; ++i) {
    Candidate &c = entry.candidate[i];
    if (c.valid && c.target_offset == target) return i;
  }
  return -1;
}

Candidate *get_candidate(uint16_t context, int target) {
  const int slot = find_candidate(context, target);
  if (slot < 0) return nullptr;
  return &contexts[context & (CONTEXTS - 1)].candidate[slot];
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) return i;
  return -1;
}

void saturating_increment(uint16_t &v) {
  if (v != 65535) ++v;
}

void learn_candidate(uint16_t context, int target, uint64_t page) {
  ContextEntry &entry = contexts[context & (CONTEXTS - 1)];
  int slot = find_candidate(context, target);
  if (slot < 0) {
    int weakest = 0;
    int weakest_score = 0x7fffffff;
    for (int i = 0; i < CANDIDATES_PER_CONTEXT; ++i) {
      Candidate &c = entry.candidate[i];
      if (!c.valid) {
        weakest = i;
        weakest_score = -1;
        break;
      }
      int score = static_cast<int>(c.support) * 8 +
                  static_cast<int>(c.timely_uses) * 4 -
                  static_cast<int>(c.late_uses + c.unused_evictions) * 2;
      if (score < weakest_score) {
        weakest_score = score;
        weakest = i;
      }
    }
    slot = weakest;
    memset(&entry.candidate[slot], 0, sizeof(Candidate));
    entry.candidate[slot].valid = true;
    entry.candidate[slot].target_offset = static_cast<uint8_t>(target);
  }

  Candidate &c = entry.candidate[slot];
  bool already_seen = false;
  for (int i = 0; i < c.page_count; ++i) {
    if (c.pages[i] == page) {
      already_seen = true;
      break;
    }
  }
  if (!already_seen) {
    saturating_increment(c.support);
    c.pages[c.page_pos] = page;
    c.page_pos = static_cast<uint8_t>((c.page_pos + 1) & 3);
    if (c.page_count < 4) ++c.page_count;
  }
}

void update_latency(uint16_t context, int target, uint64_t latency) {
  Candidate *c = get_candidate(context, target);
  if (c == nullptr) return;
  uint64_t sample = latency;
  if (sample > 65535) sample = 65535;
  if (c->avg_latency == 0) c->avg_latency = static_cast<uint16_t>(sample);
  else c->avg_latency = static_cast<uint16_t>(
      (static_cast<uint32_t>(c->avg_latency) * 3u +
       static_cast<uint32_t>(sample)) / 4u);
}

void update_context_from_fill(int set, int prefetch) {
  const unsigned set_class = static_cast<unsigned>((set >> 4) & 3);
  const unsigned token = 4u + (prefetch ? 2u : 0u) + set_class;
  activity_context = static_cast<uint16_t>(
      ((activity_context << 3) | token) & (CONTEXTS - 1));
}
}

void pf_init() {
  memset(contexts, 0, sizeof(contexts));
  memset(page_states, 0, sizeof(page_states));
  memset(pending, 0, sizeof(pending));
  activity_context = 0;
  event_clock = 0;
  pending_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++event_clock;

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const int offset = static_cast<int>(line & 63);
  const uint16_t context = activity_context;

  PageState &ps = page_states[page_hash(page)];
  if (!ps.valid || ps.page != page) {
    ps.page = page;
    ps.seen_offsets = 0;
    ps.issued_offsets = 0;
    ps.valid = true;
  }
  ps.seen_offsets |= (uint64_t(1) << offset);

  if (useful_prefetch) {
    const int p = find_pending(line);
    if (p >= 0) {
      Pending &r = pending[p];
      Candidate *c = get_candidate(r.context, r.target_offset);
      if (c != nullptr) {
        saturating_increment(c->trials);
        const uint64_t elapsed = event_clock - r.issue_clock;
        const uint64_t required = c->avg_latency;
        if (r.filled && elapsed >= required)
          saturating_increment(c->timely_uses);
        else
          saturating_increment(c->late_uses);
      }
      r.valid = false;
    }
  }

  // A demand miss to an outstanding, not-yet-filled candidate is evidence
  // that this candidate did not provide enough event-count lead time.
  if (!cache_hit) {
    const int p = find_pending(line);
    if (p >= 0 && !pending[p].filled) {
      Pending &r = pending[p];
      Candidate *c = get_candidate(r.context, r.target_offset);
      if (c != nullptr) {
        saturating_increment(c->trials);
        saturating_increment(c->late_uses);
      }
      r.valid = false;
    }
  }

  // Candidates are considered on every load. Only repeated, cross-page
  // associations with some timing/use evidence are eligible to issue.
  int best_slot = -1;
  int best_score = -1;
  ContextEntry &entry = contexts[context & (CONTEXTS - 1)];
  for (int i = 0; i < CANDIDATES_PER_CONTEXT; ++i) {
    Candidate &c = entry.candidate[i];
    if (!c.valid || c.support < MIN_DISTINCT_PAGES) continue;
    const uint64_t bit = uint64_t(1) << c.target_offset;
    if ((ps.seen_offsets & bit) || (ps.issued_offsets & bit)) continue;
    if (find_pending((page << 6) | c.target_offset) >= 0) continue;

    const bool exploring = c.trials < 2;
    if (!exploring &&
        (c.timely_uses == 0 ||
         static_cast<uint32_t>(c.timely_uses) * 2u <
             static_cast<uint32_t>(c.late_uses) + c.unused_evictions))
      continue;

    int score = static_cast<int>(c.support) * 8 +
                static_cast<int>(c.timely_uses) * 5 -
                static_cast<int>(c.late_uses + c.unused_evictions) * 3;
    if (exploring) score += 4;
    if (score > best_score) {
      best_score = score;
      best_slot = i;
    }
  }

  if (best_slot >= 0) {
    Candidate &c = entry.candidate[best_slot];
    const uint64_t target_line = (page << 6) | c.target_offset;
    const uint64_t target_addr = target_line << 6;
    const bool established = c.timely_uses >= 2 &&
        static_cast<uint32_t>(c.timely_uses) >=
            static_cast<uint32_t>(c.late_uses) + c.unused_evictions;
    const int fill_l1 = (established || c.trials == 0) ? 1 : 0;
    if (prefetch_line(target_addr, fill_l1) != 0) {
      ps.issued_offsets |= uint64_t(1) << c.target_offset;
      int p = find_pending(target_line);
      if (p < 0) {
        p = static_cast<int>(pending_cursor++ % PENDING_ENTRIES);
        pending[p].line = target_line;
        pending[p].issue_clock = event_clock;
        pending[p].fill_clock = 0;
        pending[p].context = context;
        pending[p].target_offset = c.target_offset;
        pending[p].valid = true;
        pending[p].filled = false;
      }
    }
  }

  if (!cache_hit) {
    const unsigned set_class = static_cast<unsigned>((line & 63) >> 4);
    activity_context = static_cast<uint16_t>(
        ((activity_context << 3) | set_class) & (CONTEXTS - 1));
    learn_candidate(context, offset, page);
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  ++event_clock;
  const uint64_t line = addr >> 6;

  if (prefetch) {
    const int p = find_pending(line);
    if (p >= 0) {
      pending[p].filled = true;
      pending[p].fill_clock = event_clock;
      update_latency(pending[p].context, pending[p].target_offset,
                     event_clock - pending[p].issue_clock);
    }
  }

  if (evicted_addr != 0) {
    const int p = find_pending(evicted_addr >> 6);
    if (p >= 0 && pending[p].filled) {
      Candidate *c = get_candidate(pending[p].context,
                                   pending[p].target_offset);
      if (c != nullptr) {
        saturating_increment(c->unused_evictions);
        saturating_increment(c->trials);
      }
      pending[p].valid = false;
    }
  }

  update_context_from_fill(set, prefetch);
}