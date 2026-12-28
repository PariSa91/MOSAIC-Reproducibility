#include "pf_api.h"

namespace {
static const int WINDOW_EVENTS = 16;
static const int CONTINUATION_THRESHOLD = 2;
static const int WINDOW_COUNT = 64;
static const int MODEL_COUNT = 256;
static const int CANDIDATES = 4;
static const int REQUEST_LIMIT = 2;
static const int PENDING_COUNT = 64;
static const int SPONSOR_COUNT = 128;
static const int RECENT_COUNT = 256;

struct Candidate {
  uint8_t offset;
  uint8_t support;
  uint8_t useful;
  uint8_t unused;
};
struct Model {
  uint16_t key;
  bool valid;
  Candidate candidates[CANDIDATES];
};
struct Window {
  uint16_t key;
  uint64_t page;
  uint64_t start_event;
  uint64_t activity;
  uint8_t score;
  uint8_t offsets[CANDIDATES];
  uint8_t offset_count;
  bool valid;
};
struct Pending {
  uint64_t line;
  uint64_t event;
  uint16_t key;
  uint8_t offset;
  bool valid;
};
struct Sponsor {
  uint64_t line;
  uint64_t event;
  uint16_t key;
  uint8_t offset;
  bool valid;
  bool live;
};
struct Recent {
  uint64_t line;
  uint64_t event;
  bool valid;
};

Model models[MODEL_COUNT];
Window windows[WINDOW_COUNT];
Pending pending[PENDING_COUNT];
Sponsor sponsors[SPONSOR_COUNT];
Recent recent[RECENT_COUNT];
uint64_t event_number;
unsigned window_cursor, pending_cursor, sponsor_cursor, recent_cursor;

uint32_t mix32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

uint8_t pc_class(uint64_t ip) {
  return static_cast<uint8_t>(mix32(static_cast<uint32_t>(ip) ^
                                   static_cast<uint32_t>(ip >> 32)));
}

uint16_t make_key(uint64_t ip, unsigned set) {
  return static_cast<uint16_t>((static_cast<uint16_t>(pc_class(ip)) << 6) |
                               (set & 63U));
}

Model &lookup_model(uint16_t key) {
  Model &m = models[mix32(key) % MODEL_COUNT];
  if (!m.valid || m.key != key) {
    m.valid = true;
    m.key = key;
    for (int i = 0; i < CANDIDATES; ++i) {
      m.candidates[i].offset = 255;
      m.candidates[i].support = 0;
      m.candidates[i].useful = 0;
      m.candidates[i].unused = 0;
    }
  }
  return m;
}

Candidate *find_candidate(Model &m, uint8_t offset) {
  for (int i = 0; i < CANDIDATES; ++i)
    if (m.candidates[i].offset == offset) return &m.candidates[i];
  return nullptr;
}

void train_candidate(uint16_t key, uint8_t offset) {
  Model &m = lookup_model(key);
  Candidate *found = find_candidate(m, offset);
  if (found) {
    if (found->support < 15) ++found->support;
    return;
  }
  int slot = -1;
  for (int i = 0; i < CANDIDATES; ++i) {
    if (m.candidates[i].offset == 255) { slot = i; break; }
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < CANDIDATES; ++i)
      if (m.candidates[i].support < m.candidates[slot].support) slot = i;
    if (m.candidates[slot].support > 1) {
      --m.candidates[slot].support;
      return;
    }
  }
  m.candidates[slot].offset = offset;
  m.candidates[slot].support = 1;
  m.candidates[slot].useful = 0;
  m.candidates[slot].unused = 0;
}

void finish_window(Window &w) {
  if (!w.valid) return;
  if (w.score >= CONTINUATION_THRESHOLD) {
    for (unsigned i = 0; i < w.offset_count; ++i)
      train_candidate(w.key, w.offsets[i]);
  }
  w.valid = false;
}

void record_window_access(Window &w, uint64_t line) {
  uint8_t offset = static_cast<uint8_t>(line & 63U);
  w.activity |= (uint64_t(1) << offset);
  for (unsigned i = 0; i < w.offset_count; ++i)
    if (w.offsets[i] == offset) return;
  if (w.offset_count < CANDIDATES)
    w.offsets[w.offset_count++] = offset;
}

void start_window(uint16_t key, uint64_t page, uint8_t start_offset) {
  for (int i = 0; i < WINDOW_COUNT; ++i) {
    Window &w = windows[i];
    if (w.valid && w.key == key && w.page == page) finish_window(w);
  }
  Window &w = windows[window_cursor++ % WINDOW_COUNT];
  finish_window(w);
  w.key = key;
  w.page = page;
  w.start_event = event_number;
  w.activity = uint64_t(1) << start_offset;
  w.score = 1;
  w.offset_count = 0;
  w.valid = true;
}

bool recently_requested(uint64_t line) {
  for (int i = 0; i < RECENT_COUNT; ++i)
    if (recent[i].valid && recent[i].line == line &&
        event_number - recent[i].event <= 256) return true;
  return false;
}

void remember_request(uint64_t line) {
  Recent &r = recent[recent_cursor++ % RECENT_COUNT];
  r.line = line;
  r.event = event_number;
  r.valid = true;
}

void feedback(uint16_t key, uint8_t offset, bool useful) {
  Model &m = lookup_model(key);
  Candidate *c = find_candidate(m, offset);
  if (!c) return;
  uint8_t &counter = useful ? c->useful : c->unused;
  if (counter < 15) ++counter;
  if (useful) {
    if (c->support < 15) ++c->support;
  } else if (c->support > 0) {
    --c->support;
  }
}

void mark_used(uint64_t line) {
  for (int i = 0; i < SPONSOR_COUNT; ++i) {
    Sponsor &s = sponsors[i];
    if (s.valid && s.live && s.line == line) {
      feedback(s.key, s.offset, true);
      s.live = false;
    }
  }
}

void mark_evicted(uint64_t line) {
  for (int i = 0; i < SPONSOR_COUNT; ++i) {
    Sponsor &s = sponsors[i];
    if (s.valid && s.live && s.line == line) {
      feedback(s.key, s.offset, false);
      s.live = false;
    }
  }
}

void issue_candidates(uint16_t key, uint64_t page, uint8_t current_offset) {
  Model &m = lookup_model(key);
  bool tried[CANDIDATES] = {};
  int issued = 0;
  while (issued < REQUEST_LIMIT) {
    int best = -1;
    int best_score = 0;
    for (int i = 0; i < CANDIDATES; ++i) {
      const Candidate &c = m.candidates[i];
      if (tried[i] || c.offset >= 64 || c.offset == current_offset ||
          c.support < 2) continue;
      int score = static_cast<int>(c.support) * 4 + c.useful - c.unused * 2;
      if (score > best_score) { best_score = score; best = i; }
    }
    if (best < 0) break;
    tried[best] = true;
    const Candidate &c = m.candidates[best];
    if (c.unused >= c.useful + 3) continue;
    uint64_t target = (page << 6) | c.offset;
    if (recently_requested(target)) continue;
    if (!prefetch_line(target << 6, 1)) continue;
    remember_request(target);
    Pending &p = pending[pending_cursor++ % PENDING_COUNT];
    p.line = target;
    p.event = event_number;
    p.key = key;
    p.offset = c.offset;
    p.valid = true;
    ++issued;
  }
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING_COUNT; ++i)
    if (pending[i].valid && pending[i].line == line &&
        event_number - pending[i].event <= 4096) return i;
  return -1;
}
}

void pf_init() {
  memset(models, 0, sizeof(models));
  memset(windows, 0, sizeof(windows));
  memset(pending, 0, sizeof(pending));
  memset(sponsors, 0, sizeof(sponsors));
  memset(recent, 0, sizeof(recent));
  event_number = 0;
  window_cursor = pending_cursor = sponsor_cursor = recent_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++event_number;
  uint64_t line = addr >> 6;
  uint64_t page = line >> 6;
  uint8_t offset = static_cast<uint8_t>(line & 63U);
  uint16_t key = make_key(ip, offset);

  if (useful_prefetch) mark_used(line);

  for (int i = 0; i < WINDOW_COUNT; ++i) {
    Window &w = windows[i];
    if (!w.valid) continue;
    if (event_number - w.start_event > WINDOW_EVENTS) {
      finish_window(w);
      continue;
    }
    if (w.page == page) record_window_access(w, line);
    if (useful_prefetch && w.key == key && w.score < 15) ++w.score;
  }

  // A useful first use is the handoff point that begins a new bounded episode.
  if (useful_prefetch) start_window(key, page, offset);

  // The model lookup runs on every load; episode evidence, not address stride,
  // determines whether this load has supported continuation candidates.
  issue_candidates(key, page, offset);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) mark_evicted(evicted_addr >> 6);
  if (!prefetch) return;
  uint64_t line = addr >> 6;
  int p = find_pending(line);
  if (p < 0) return;
  Pending saved = pending[p];
  pending[p].valid = false;
  Sponsor &s = sponsors[sponsor_cursor++ % SPONSOR_COUNT];
  if (s.valid && s.live) feedback(s.key, s.offset, false);
  s.line = line;
  s.event = event_number;
  s.key = saved.key;
  s.offset = saved.offset;
  s.valid = true;
  s.live = true;
}