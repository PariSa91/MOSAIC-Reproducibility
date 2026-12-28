#include "pf_api.h"

namespace {
constexpr int PAGE_COUNT = 64;
constexpr int CONTEXT_COUNT = 4;
constexpr int CANDIDATES = 3;
constexpr int EVENT_COUNT = 256;
constexpr int RESIDENT_COUNT = 512;
static const int BOUNDARY_WINDOW = 96;
static const int EARLY_MARGIN = 3;

struct Candidate {
  uint16_t lead;
  uint16_t fill_lag;
  uint8_t offset;
  uint8_t support;
  uint8_t issued;
  uint8_t useful;
  uint8_t bad;
  uint8_t lag_samples;
};

struct Context {
  Candidate candidate[CANDIDATES];
};

struct PageState {
  uint64_t page;
  uint64_t seen;
  uint32_t start;
  uint8_t valid;
  uint8_t active;
  uint8_t active_context;
  uint8_t issued_mask;
  Context context[CONTEXT_COUNT];
};

struct Event {
  uint64_t line;
  uint64_t page;
  uint32_t issue_clock;
  uint16_t fill_lag;
  uint8_t page_slot;
  uint8_t context;
  uint8_t candidate;
  uint8_t state; // 0 empty, 1 awaiting fill, 2 filled, 3 used
};

struct Resident {
  uint64_t line;
  uint8_t valid;
};

PageState pages[PAGE_COUNT];
Event events[EVENT_COUNT];
Resident residents[RESIDENT_COUNT];
uint32_t load_clock;

inline uint32_t page_hash(uint64_t page) {
  page ^= page >> 17;
  page ^= page >> 9;
  return static_cast<uint32_t>(page) & (PAGE_COUNT - 1);
}

inline uint32_t event_hash(uint64_t line) {
  line ^= line >> 17;
  line ^= line >> 9;
  return static_cast<uint32_t>(line) & (EVENT_COUNT - 1);
}

inline uint32_t resident_hash(uint64_t line) {
  line ^= line >> 13;
  line ^= line >> 7;
  return static_cast<uint32_t>(line) & (RESIDENT_COUNT - 1);
}

inline void sat_inc(uint8_t &v) {
  if (v != 255) ++v;
}

PageState &get_page(uint64_t page, uint32_t &slot) {
  slot = page_hash(page);
  PageState &p = pages[slot];
  if (!p.valid || p.page != page) {
    memset(&p, 0, sizeof(p));
    p.page = page;
    p.valid = 1;
  }
  return p;
}

int find_candidate(Context &ctx, uint8_t offset, bool create) {
  int empty = -1;
  int weakest = 0;
  uint8_t least_support = 255;
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &c = ctx.candidate[i];
    if (c.support != 0 && c.offset == offset) return i;
    if (c.support == 0) {
      if (empty < 0) empty = i;
    } else if (c.support < least_support) {
      least_support = c.support;
      weakest = i;
    }
  }
  if (!create) return -1;
  const int chosen = empty >= 0 ? empty : weakest;
  memset(&ctx.candidate[chosen], 0, sizeof(Candidate));
  ctx.candidate[chosen].offset = offset;
  return chosen;
}

bool is_resident(uint64_t line) {
  const Resident &r = residents[resident_hash(line)];
  return r.valid && r.line == line;
}

Event *find_event(uint64_t line) {
  Event &e = events[event_hash(line)];
  return e.state != 0 && e.line == line ? &e : nullptr;
}

void record_target(PageState &p, uint32_t page_slot, uint8_t offset, uint32_t elapsed) {
  if (!p.active || offset >= 64 || elapsed > BOUNDARY_WINDOW) return;
  const uint64_t bit = uint64_t(1) << offset;
  if (p.seen & bit) return;
  p.seen |= bit;

  Candidate &c = p.context[p.active_context].candidate[
      find_candidate(p.context[p.active_context], offset, true)];
  if (c.support == 0) {
    c.lead = static_cast<uint16_t>(std::min<uint32_t>(elapsed, 65535));
  } else {
    const int diff = static_cast<int>(elapsed) - static_cast<int>(c.lead);
    const int divisor = static_cast<int>(c.support) + 1;
    int updated = static_cast<int>(c.lead) + diff / divisor;
    if (updated < 0) updated = 0;
    if (updated > 65535) updated = 65535;
    c.lead = static_cast<uint16_t>(updated);
  }
  sat_inc(c.support);
  (void)page_slot;
}

void note_useful(Event &e) {
  if (e.state != 2 || e.page_slot >= PAGE_COUNT || e.context >= CONTEXT_COUNT ||
      e.candidate >= CANDIDATES)
    return;
  PageState &p = pages[e.page_slot];
  if (!p.valid || p.page != e.page) return;
  Candidate &c = p.context[e.context].candidate[e.candidate];
  sat_inc(c.useful);
  e.state = 3;
}

void note_fill_lag(Event &e, uint32_t lag) {
  if (e.page_slot >= PAGE_COUNT || e.context >= CONTEXT_COUNT || e.candidate >= CANDIDATES)
    return;
  PageState &p = pages[e.page_slot];
  if (!p.valid || p.page != e.page) return;
  Candidate &c = p.context[e.context].candidate[e.candidate];
  const uint16_t value = static_cast<uint16_t>(std::min<uint32_t>(lag, 65535));
  if (c.lag_samples == 0) {
    c.fill_lag = value;
  } else {
    const int diff = static_cast<int>(value) - static_cast<int>(c.fill_lag);
    const int updated = static_cast<int>(c.fill_lag) + diff / (static_cast<int>(c.lag_samples) + 1);
    c.fill_lag = static_cast<uint16_t>(std::max(0, std::min(65535, updated)));
  }
  sat_inc(c.lag_samples);
}

void run_scheduler(PageState &p, uint32_t page_slot, uint64_t page_base,
                   uint64_t current_line, uint32_t elapsed) {
  if (!p.active || elapsed > BOUNDARY_WINDOW) return;
  Context &ctx = p.context[p.active_context];
  for (int i = 0; i < CANDIDATES; ++i) {
    Candidate &c = ctx.candidate[i];
    if (c.support < 2 || (p.issued_mask & (1u << i))) continue;
    if (c.issued >= 4 && c.bad >= static_cast<uint8_t>(c.useful + 3)) continue;

    int launch_at = static_cast<int>(c.lead) - static_cast<int>(c.fill_lag) - EARLY_MARGIN;
    if (launch_at < 0) launch_at = 0;
    if (elapsed < static_cast<uint32_t>(launch_at)) continue;

    const uint64_t target = page_base | static_cast<uint64_t>(c.offset);
    if (target == current_line || is_resident(target) || find_event(target) != nullptr)
      continue;

    // A small number of exploratory L1 fills provides timely-use evidence;
    // weaker candidates remain L2-only until repeated usefulness is observed.
    const bool proven_l1 = c.useful >= 2 && c.useful >= c.issued / 2 && c.bad <= c.useful;
    const bool explore_l1 = c.issued < 2 && c.support >= 3 && c.bad == 0;
    const int fill_l1 = (proven_l1 || explore_l1) ? 1 : 0;
    if (prefetch_line(target << 6, fill_l1) == 0) break;

    Event &e = events[event_hash(target)];
    e.line = target;
    e.page = p.page;
    e.issue_clock = load_clock;
    e.fill_lag = 0;
    e.page_slot = static_cast<uint8_t>(page_slot);
    e.context = p.active_context;
    e.candidate = static_cast<uint8_t>(i);
    e.state = 1;
    sat_inc(c.issued);
    p.issued_mask |= static_cast<uint8_t>(1u << i);
  }
}

} // namespace

void pf_init() {
  memset(pages, 0, sizeof(pages));
  memset(events, 0, sizeof(events));
  memset(residents, 0, sizeof(residents));
  load_clock = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  ++load_clock;

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63);
  uint32_t page_slot;
  PageState &p = get_page(page, page_slot);

  if (useful_prefetch) {
    Event *e = find_event(line);
    if (e != nullptr) note_useful(*e);
  }

  int boundary_context = -1;
  if (offset == 0) boundary_context = 0;
  else if (offset == 1) boundary_context = 1;
  else if (offset == 62) boundary_context = 2;
  else if (offset == 63) boundary_context = 3;

  if (boundary_context >= 0) {
    // A boundary-near demand ends the previous episode and initiates a new one.
    p.active = 1;
    p.active_context = static_cast<uint8_t>(boundary_context);
    p.start = load_clock;
    p.seen = uint64_t(1) << offset;
    p.issued_mask = 0;
    run_scheduler(p, page_slot, page << 6, line, 0);
  } else if (p.active) {
    const uint32_t elapsed = load_clock - p.start;
    if (elapsed > BOUNDARY_WINDOW) {
      p.active = 0;
    } else {
      record_target(p, page_slot, offset, elapsed);
      run_scheduler(p, page_slot, page << 6, line, elapsed);
    }
  }
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    Resident &old = residents[resident_hash(old_line)];
    if (old.valid && old.line == old_line) old.valid = 0;

    Event *old_event = find_event(old_line);
    if (old_event != nullptr) {
      if (old_event->state == 2 && old_event->page_slot < PAGE_COUNT &&
          old_event->context < CONTEXT_COUNT && old_event->candidate < CANDIDATES) {
        PageState &p = pages[old_event->page_slot];
        if (p.valid && p.page == old_event->page) {
          sat_inc(p.context[old_event->context].candidate[old_event->candidate].bad);
        }
      }
      old_event->state = 0;
    }
  }

  Resident &r = residents[resident_hash(line)];
  r.line = line;
  r.valid = 1;

  if (prefetch) {
    Event &e = events[event_hash(line)];
    if (e.state == 0 || e.line != line) {
      e.line = line;
      e.page = line >> 6;
      e.issue_clock = load_clock;
      e.fill_lag = 0;
      e.page_slot = 255;
      e.context = 255;
      e.candidate = 255;
      e.state = 1;
    }
    const uint32_t lag = load_clock - e.issue_clock;
    e.fill_lag = static_cast<uint16_t>(std::min<uint32_t>(lag, 65535));
    note_fill_lag(e, lag);
    e.state = 2;
  }
}