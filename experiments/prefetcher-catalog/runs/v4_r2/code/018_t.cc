#include "pf_api.h"

namespace {
static const int L1_CONFIDENCE = 5;
static const int MAX_PAGE_LAG = 24;
constexpr int PC_ENTRIES = 1024;
constexpr int DELTA_CONTEXTS = 2;
constexpr int FOOTPRINT_ENTRIES = 1024;
constexpr int TARGETS_PER_TRIGGER = 6;
constexpr int PAGE_HISTORY = 24;
constexpr int RECENT_LINES = 128;
constexpr int PENDING_ENTRIES = 32;
constexpr int SPONSORS = 128;

struct DeltaContext {
  int64_t context;
  int64_t outcome;
  uint8_t count;
  bool valid;
};
struct PCEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t last_delta;
  bool valid;
  bool have_delta;
  DeltaContext contexts[DELTA_CONTEXTS];
};
struct Target {
  uint8_t offset;
  uint8_t count;
};
struct FootprintEntry {
  uint16_t key;
  bool valid;
  Target targets[TARGETS_PER_TRIGGER];
};
struct HistoryEntry {
  uint64_t page;
  uint64_t event;
  uint16_t key;
  uint8_t offset;
  bool valid;
};
struct RecentEntry {
  uint64_t line;
  uint64_t event;
  bool valid;
};
struct PendingEntry {
  uint64_t line;
  uint64_t event;
  uint8_t pc_class;
  bool valid;
};
struct SponsorEntry {
  uint64_t target_line;
  uint64_t displaced_line;
  uint64_t event;
  uint8_t pc_class;
  bool valid;
  bool target_live;
  bool displaced_seen;
};
struct Candidate {
  uint64_t line;
  int score;
  bool valid;
};

PCEntry pc_table[PC_ENTRIES];
FootprintEntry footprint_table[FOOTPRINT_ENTRIES];
HistoryEntry history[PAGE_HISTORY];
RecentEntry recent[RECENT_LINES];
PendingEntry pending[PENDING_ENTRIES];
SponsorEntry sponsors[SPONSORS];
uint8_t useful_by_class[64];
uint8_t unused_by_class[64];
uint8_t displaced_reuse_by_class[64];
uint64_t event_number;
unsigned history_cursor;
unsigned recent_cursor;

uint32_t mix32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

uint32_t fold_ip(uint64_t ip) {
  return mix32(static_cast<uint32_t>(ip) ^ static_cast<uint32_t>(ip >> 32));
}

uint16_t make_trigger_key(uint64_t ip, uint8_t offset) {
  uint16_t pc_class = static_cast<uint16_t>(fold_ip(ip) & 1023U);
  return static_cast<uint16_t>((pc_class << 6) | offset);
}

uint8_t make_pc_class(uint64_t ip) {
  return static_cast<uint8_t>(fold_ip(ip) & 63U);
}

FootprintEntry &lookup_footprint(uint16_t key) {
  unsigned index = mix32(static_cast<uint32_t>(key) * 0x9e3779b9U) % FOOTPRINT_ENTRIES;
  FootprintEntry &entry = footprint_table[index];
  if (!entry.valid || entry.key != key) {
    entry.valid = true;
    entry.key = key;
    for (int i = 0; i < TARGETS_PER_TRIGGER; ++i) {
      entry.targets[i].offset = 255;
      entry.targets[i].count = 0;
    }
  }
  return entry;
}

void learn_target(uint16_t key, uint8_t offset) {
  FootprintEntry &entry = lookup_footprint(key);
  int empty = -1;
  int weakest = 0;
  for (int i = 0; i < TARGETS_PER_TRIGGER; ++i) {
    if (entry.targets[i].offset == offset) {
      if (entry.targets[i].count < 15) ++entry.targets[i].count;
      return;
    }
    if (entry.targets[i].offset == 255 && empty < 0) empty = i;
    if (entry.targets[i].count < entry.targets[weakest].count) weakest = i;
  }
  int slot = empty >= 0 ? empty : weakest;
  if (empty >= 0 || entry.targets[slot].count <= 1) {
    entry.targets[slot].offset = offset;
    entry.targets[slot].count = 1;
  } else {
    --entry.targets[slot].count;
  }
}

bool was_requested_recently(uint64_t line) {
  for (int i = 0; i < RECENT_LINES; ++i) {
    if (recent[i].valid && recent[i].line == line &&
        event_number - recent[i].event <= RECENT_LINES) return true;
  }
  return false;
}

void remember_request(uint64_t line) {
  RecentEntry &r = recent[recent_cursor++ % RECENT_LINES];
  r.line = line;
  r.event = event_number;
  r.valid = true;
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_ENTRIES; ++i)
    if (pending[i].valid && pending[i].line == line) return i;
  return -1;
}

void add_candidate(Candidate *candidates, int &count, uint64_t line, int score) {
  for (int i = 0; i < count; ++i) {
    if (candidates[i].line == line) {
      candidates[i].score += score;
      return;
    }
  }
  if (count < 4) {
    candidates[count].line = line;
    candidates[count].score = score;
    candidates[count].valid = true;
    ++count;
  }
}

bool compute_delta_target(uint64_t line, int64_t delta, uint64_t &target) {
  if (delta > 0) {
    uint64_t amount = static_cast<uint64_t>(delta);
    if (line > UINT64_MAX - amount) return false;
    target = line + amount;
    return true;
  }
  if (delta < 0) {
    uint64_t amount = static_cast<uint64_t>(-(delta + 1)) + 1;
    if (line < amount) return false;
    target = line - amount;
    return true;
  }
  return false;
}

void train_and_predict_delta(PCEntry &entry, uint64_t line, bool &has_prediction,
                             int64_t &predicted_delta, int &confidence) {
  has_prediction = false;
  confidence = 0;
  if (!entry.valid) {
    entry.valid = true;
    entry.last_line = line;
    entry.have_delta = false;
    return;
  }

  int64_t observed_delta = static_cast<int64_t>(line) - static_cast<int64_t>(entry.last_line);
  if (observed_delta != 0 && entry.have_delta) {
    int slot = -1;
    int weakest = 0;
    for (int i = 0; i < DELTA_CONTEXTS; ++i) {
      DeltaContext &c = entry.contexts[i];
      if (c.valid && c.context == entry.last_delta) {
        slot = i;
        break;
      }
      if (!c.valid && slot < 0) slot = i;
      if (c.count < entry.contexts[weakest].count) weakest = i;
    }
    if (slot < 0) slot = weakest;
    DeltaContext &learn = entry.contexts[slot];
    if (!learn.valid || learn.context != entry.last_delta || learn.outcome != observed_delta) {
      if (learn.valid && learn.context == entry.last_delta && learn.count > 1) {
        --learn.count;
      } else {
        learn.context = entry.last_delta;
        learn.outcome = observed_delta;
        learn.count = 1;
        learn.valid = true;
      }
    } else if (learn.count < 15) {
      ++learn.count;
    }
  }

  if (observed_delta != 0) {
    for (int i = 0; i < DELTA_CONTEXTS; ++i) {
      const DeltaContext &c = entry.contexts[i];
      if (c.valid && c.context == observed_delta && c.count >= 2) {
        has_prediction = true;
        predicted_delta = c.outcome;
        confidence = c.count;
        break;
      }
    }
    entry.last_delta = observed_delta;
    entry.have_delta = true;
  }
  entry.last_line = line;
}

void record_sponsor(uint64_t line, uint64_t displaced, uint8_t pc_class) {
  int slot = -1;
  for (int i = 0; i < SPONSORS; ++i) {
    if (!sponsors[i].valid || event_number - sponsors[i].event > 4096) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < SPONSORS; ++i)
      if (sponsors[i].event < sponsors[slot].event) slot = i;
  }
  SponsorEntry &s = sponsors[slot];
  s.target_line = line;
  s.displaced_line = displaced >> 6;
  s.event = event_number;
  s.pc_class = pc_class & 63U;
  s.valid = true;
  s.target_live = true;
  s.displaced_seen = false;
}

void saturating_increment(uint8_t &value) {
  if (value < 15) ++value;
}

bool choose_l1(uint8_t pc_class) {
  unsigned c = pc_class & 63U;
  // Victim-reuse evidence is included with target usefulness and unused fills;
  // it changes placement without silencing either candidate-generating signal.
  return displaced_reuse_by_class[c] <= useful_by_class[c] + 1 &&
         unused_by_class[c] <= useful_by_class[c] + 2;
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(footprint_table, 0, sizeof(footprint_table));
  memset(history, 0, sizeof(history));
  memset(recent, 0, sizeof(recent));
  memset(pending, 0, sizeof(pending));
  memset(sponsors, 0, sizeof(sponsors));
  memset(useful_by_class, 0, sizeof(useful_by_class));
  memset(unused_by_class, 0, sizeof(unused_by_class));
  memset(displaced_reuse_by_class, 0, sizeof(displaced_reuse_by_class));
  event_number = 0;
  history_cursor = 0;
  recent_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++event_number;
  uint64_t line = addr >> 6;
  uint64_t page = line >> 6;
  uint8_t offset = static_cast<uint8_t>(line & 63U);
  uint8_t pc_class = make_pc_class(ip);

  for (int i = 0; i < SPONSORS; ++i) {
    SponsorEntry &s = sponsors[i];
    if (!s.valid || event_number - s.event > 4096) continue;
    if (s.target_live && s.target_line == line && useful_prefetch) {
      s.target_live = false;
      saturating_increment(useful_by_class[s.pc_class]);
    }
    if (!s.displaced_seen && s.displaced_line == line && s.displaced_line != 0) {
      s.displaced_seen = true;
      saturating_increment(displaced_reuse_by_class[s.pc_class]);
    }
  }

  uint16_t trigger_key = make_trigger_key(ip, offset);
  for (int i = 0; i < PAGE_HISTORY; ++i) {
    const HistoryEntry &h = history[i];
    if (!h.valid || h.page != page || h.offset == offset ||
        event_number - h.event > MAX_PAGE_LAG) continue;
    bool newer = false;
    for (int j = 0; j < PAGE_HISTORY; ++j) {
      const HistoryEntry &other = history[j];
      if (other.valid && other.page == page && other.key == h.key &&
          other.event > h.event && other.event < event_number) {
        newer = true;
        break;
      }
    }
    if (!newer) learn_target(h.key, offset);
  }

  PCEntry &pc = pc_table[fold_ip(ip) % PC_ENTRIES];
  if (!pc.valid || pc.tag != ip) {
    memset(&pc, 0, sizeof(pc));
    pc.valid = true;
    pc.tag = ip;
    pc.last_line = line;
  }
  bool has_delta_prediction = false;
  int64_t predicted_delta = 0;
  int delta_confidence = 0;
  train_and_predict_delta(pc, line, has_delta_prediction, predicted_delta, delta_confidence);

  Candidate candidates[4] = {};
  int candidate_count = 0;
  if (has_delta_prediction) {
    uint64_t target_line = 0;
    if (compute_delta_target(line, predicted_delta, target_line) && target_line != line)
      add_candidate(candidates, candidate_count, target_line, 2 + delta_confidence);
  }

  FootprintEntry &footprint = lookup_footprint(trigger_key);
  for (int i = 0; i < TARGETS_PER_TRIGGER; ++i) {
    const Target &t = footprint.targets[i];
    if (t.offset >= 64 || t.offset == offset || t.count < 2) continue;
    uint64_t target_line = (page << 6) | t.offset;
    add_candidate(candidates, candidate_count, target_line, 1 + t.count);
  }

  int best = -1;
  for (int i = 0; i < candidate_count; ++i) {
    if (!candidates[i].valid || was_requested_recently(candidates[i].line)) continue;
    if (best < 0 || candidates[i].score > candidates[best].score) best = i;
  }
  if (best >= 0) {
    Candidate &chosen = candidates[best];
    bool fill_l1 = chosen.score >= L1_CONFIDENCE && choose_l1(pc_class);
    if (prefetch_line(chosen.line << 6, fill_l1 ? 1 : 0) != 0) {
      remember_request(chosen.line);
      if (fill_l1) {
        int slot = -1;
        for (int i = 0; i < PENDING_ENTRIES; ++i) {
          if (!pending[i].valid || event_number - pending[i].event > 4096) {
            slot = i;
            break;
          }
        }
        if (slot < 0) {
          slot = 0;
          for (int i = 1; i < PENDING_ENTRIES; ++i)
            if (pending[i].event < pending[slot].event) slot = i;
        }
        pending[slot].line = chosen.line;
        pending[slot].event = event_number;
        pending[slot].pc_class = pc_class;
        pending[slot].valid = true;
      }
    }
  }

  HistoryEntry &h = history[history_cursor++ % PAGE_HISTORY];
  h.page = page;
  h.event = event_number;
  h.key = trigger_key;
  h.offset = offset;
  h.valid = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  uint64_t line = addr >> 6;
  if (evicted_addr != 0) {
    uint64_t evicted_line = evicted_addr >> 6;
    for (int i = 0; i < SPONSORS; ++i) {
      SponsorEntry &s = sponsors[i];
      if (s.valid && s.target_live && s.target_line == evicted_line) {
        s.target_live = false;
        saturating_increment(unused_by_class[s.pc_class]);
      }
    }
  }
  if (!prefetch) return;
  int pslot = find_pending(line);
  if (pslot < 0) return;
  PendingEntry p = pending[pslot];
  pending[pslot].valid = false;
  record_sponsor(line, evicted_addr, p.pc_class);
}