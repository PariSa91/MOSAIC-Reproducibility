#include "pf_api.h"

namespace {
#define CANDIDATES_PER_LOAD 2
static const int MIN_TARGET_SUPPORT = 3;
static const int FAST_LAG = 3;

constexpr int TRIGGER_ENTRIES = 2048;
constexpr int TARGETS_PER_TRIGGER = 4;
constexpr int PAGE_HISTORY = 24;
constexpr int MAX_TARGET_LAG = 8;
constexpr int SPONSORS = 128;
constexpr int PENDING = 32;
constexpr int RECENT_REQUESTS = 256;

struct Target {
  uint8_t offset;
  uint8_t count;
  uint8_t fast_count;
};
struct TriggerEntry {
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
struct PendingEntry {
  uint64_t line;
  uint64_t event;
  uint16_t trigger_class;
  uint8_t pressure;
  bool valid;
};
struct SponsorEntry {
  uint64_t target_line;
  uint64_t displaced_line;
  uint64_t event;
  uint16_t trigger_class;
  uint8_t pressure;
  uint8_t set;
  bool valid;
  bool target_live;
  bool target_used;
  bool displaced_seen;
};
struct RecentEntry {
  uint64_t line;
  uint64_t event;
  bool valid;
};

TriggerEntry trigger_table[TRIGGER_ENTRIES];
HistoryEntry history[PAGE_HISTORY];
PendingEntry pending[PENDING];
SponsorEntry sponsors[SPONSORS];
RecentEntry recent[RECENT_REQUESTS];
uint8_t useful_count[128][4];
uint8_t unused_count[128][4];
uint8_t displaced_reuse_count[128][4];
uint16_t sponsored_in_set[64];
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

uint16_t make_key(uint64_t ip, uint8_t offset) {
  uint16_t pc_class = static_cast<uint16_t>(mix32(static_cast<uint32_t>(ip) ^
                                  static_cast<uint32_t>(ip >> 32)) & 1023U);
  return static_cast<uint16_t>((pc_class << 6) | offset);
}

TriggerEntry &lookup_trigger(uint16_t key) {
  unsigned index = mix32(static_cast<uint32_t>(key) * 0x9e3779b9U) % TRIGGER_ENTRIES;
  TriggerEntry &entry = trigger_table[index];
  if (!entry.valid || entry.key != key) {
    entry.valid = true;
    entry.key = key;
    for (int i = 0; i < TARGETS_PER_TRIGGER; ++i) {
      entry.targets[i].offset = 255;
      entry.targets[i].count = 0;
      entry.targets[i].fast_count = 0;
    }
  }
  return entry;
}

void learn_target(uint16_t key, uint8_t offset, uint64_t lag) {
  TriggerEntry &entry = lookup_trigger(key);
  int empty = -1;
  int weakest = 0;
  for (int i = 0; i < TARGETS_PER_TRIGGER; ++i) {
    if (entry.targets[i].offset == offset) {
      if (entry.targets[i].count < 15) ++entry.targets[i].count;
      if (lag <= FAST_LAG && entry.targets[i].fast_count < 15)
        ++entry.targets[i].fast_count;
      return;
    }
    if (entry.targets[i].offset == 255 && empty < 0) empty = i;
    if (entry.targets[i].count < entry.targets[weakest].count) weakest = i;
  }
  int slot = empty >= 0 ? empty : weakest;
  if (empty >= 0 || entry.targets[slot].count <= 1) {
    entry.targets[slot].offset = offset;
    entry.targets[slot].count = 1;
    entry.targets[slot].fast_count = lag <= FAST_LAG ? 1 : 0;
  } else {
    --entry.targets[slot].count;
  }
}

uint8_t pressure_bucket(unsigned set) {
  unsigned n = sponsored_in_set[set & 63U];
  if (n == 0) return 0;
  if (n <= 2) return 1;
  if (n <= 5) return 2;
  return 3;
}

bool was_requested_recently(uint64_t line) {
  for (int i = 0; i < RECENT_REQUESTS; ++i) {
    if (recent[i].valid && recent[i].line == line &&
        event_number - recent[i].event <= 256) return true;
  }
  return false;
}

void remember_request(uint64_t line) {
  RecentEntry &r = recent[recent_cursor++ % RECENT_REQUESTS];
  r.line = line;
  r.event = event_number;
  r.valid = true;
}

int find_pending(uint64_t line) {
  for (int i = 0; i < PENDING; ++i)
    if (pending[i].valid && pending[i].line == line) return i;
  return -1;
}

void add_sponsor(uint64_t line, uint64_t displaced, const PendingEntry &p,
                 unsigned set) {
  int slot = -1;
  for (int i = 0; i < SPONSORS; ++i) {
    if (!sponsors[i].valid) { slot = i; break; }
    if (event_number - sponsors[i].event > 4096) {
      if (sponsors[i].target_live && sponsored_in_set[sponsors[i].set])
        --sponsored_in_set[sponsors[i].set];
      sponsors[i].valid = false;
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < SPONSORS; ++i)
      if (sponsors[i].event < sponsors[slot].event) slot = i;
    if (sponsors[slot].target_live && sponsored_in_set[sponsors[slot].set])
      --sponsored_in_set[sponsors[slot].set];
  }
  SponsorEntry &s = sponsors[slot];
  s.target_line = line;
  s.displaced_line = displaced >> 6;
  s.event = event_number;
  s.trigger_class = p.trigger_class & 127U;
  s.pressure = p.pressure & 3U;
  s.set = static_cast<uint8_t>(set & 63U);
  s.valid = true;
  s.target_live = true;
  s.target_used = false;
  s.displaced_seen = false;
  if (sponsored_in_set[s.set] < 65535) ++sponsored_in_set[s.set];
}

void finish_target(SponsorEntry &s, bool used) {
  if (!s.target_live) return;
  s.target_live = false;
  s.target_used = used;
  if (sponsored_in_set[s.set]) --sponsored_in_set[s.set];
  unsigned c = s.trigger_class & 127U;
  unsigned b = s.pressure & 3U;
  uint8_t &counter = used ? useful_count[c][b] : unused_count[c][b];
  if (counter < 15) ++counter;
}

void expire_sponsors() {
  for (int i = 0; i < SPONSORS; ++i) {
    SponsorEntry &s = sponsors[i];
    if (s.valid && event_number - s.event > 4096) {
      // A still-live target that expired without a demand use is negative evidence.
      if (s.target_live) finish_target(s, false);
      s.valid = false;
    }
  }
}

// Return 1 for L1, 0 for L2, and -1 for suppress.
int destination(uint16_t trigger_class, uint8_t pressure) {
  unsigned c = trigger_class & 127U;
  unsigned b = pressure & 3U;
  unsigned u = useful_count[c][b];
  unsigned x = unused_count[c][b];
  unsigned r = displaced_reuse_count[c][b];
  if (x >= 4 && u == 0) return -1;
  if (x >= 6 && u * 2 < x) return -1;
  if (x >= 3 && u * 2 < x) return 0;
  if (u >= 2 && x <= u + 1 && r <= u && pressure <= 2) return 1;
  if (pressure == 3) return 0;
  return 1;
}
}

void pf_init() {
  memset(trigger_table, 0, sizeof(trigger_table));
  memset(history, 0, sizeof(history));
  memset(pending, 0, sizeof(pending));
  memset(sponsors, 0, sizeof(sponsors));
  memset(recent, 0, sizeof(recent));
  memset(useful_count, 0, sizeof(useful_count));
  memset(unused_count, 0, sizeof(unused_count));
  memset(displaced_reuse_count, 0, sizeof(displaced_reuse_count));
  memset(sponsored_in_set, 0, sizeof(sponsored_in_set));
  event_number = 0;
  history_cursor = 0;
  recent_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++event_number;
  expire_sponsors();
  uint64_t line = addr >> 6;
  uint64_t page = line >> 6;
  uint8_t offset = static_cast<uint8_t>(line & 63U);
  uint16_t key = make_key(ip, offset);
  uint16_t trigger_class = static_cast<uint16_t>((key >> 6) & 127U);

  // Attribute first demand use to the actual prefetched line.
  for (int i = 0; i < SPONSORS; ++i) {
    SponsorEntry &s = sponsors[i];
    if (s.valid && s.target_live && s.target_line == line && useful_prefetch)
      finish_target(s, true);
    if (s.valid && s.displaced_line == line && !s.displaced_seen) {
      s.displaced_seen = true;
      unsigned c = s.trigger_class & 127U;
      unsigned b = s.pressure & 3U;
      if (displaced_reuse_count[c][b] < 15) ++displaced_reuse_count[c][b];
    }
  }

  // Learn short-lag, ordered same-page transitions, retaining the most recent
  // occurrence of each trigger to avoid inflating support with duplicate history.
  for (int i = 0; i < PAGE_HISTORY; ++i) {
    HistoryEntry &h = history[i];
    if (!h.valid || h.page != page || h.offset == offset ||
        event_number - h.event > MAX_TARGET_LAG) continue;
    bool newer_same_trigger = false;
    for (int j = 0; j < PAGE_HISTORY; ++j) {
      const HistoryEntry &other = history[j];
      if (other.valid && other.page == page && other.key == h.key &&
          other.event > h.event && other.event < event_number) {
        newer_same_trigger = true;
        break;
      }
    }
    if (!newer_same_trigger)
      learn_target(h.key, offset, event_number - h.event);
  }

  TriggerEntry &entry = lookup_trigger(key);
  int issued = 0;
  bool tried[TARGETS_PER_TRIGGER] = {};
  for (int attempt = 0; attempt < TARGETS_PER_TRIGGER && issued < CANDIDATES_PER_LOAD; ++attempt) {
    int best = -1;
    uint8_t best_count = 0;
    for (int i = 0; i < TARGETS_PER_TRIGGER; ++i) {
      const Target &t = entry.targets[i];
      if (tried[i] || t.offset >= 64 || t.offset == offset ||
          t.count < MIN_TARGET_SUPPORT || t.fast_count == 0) continue;
      if (best < 0 || t.count > best_count) {
        best = i;
        best_count = t.count;
      }
    }
    if (best < 0) break;
    tried[best] = true;
    Target t = entry.targets[best];
    uint64_t target_line = (page << 6) | t.offset;
    if (was_requested_recently(target_line)) continue;
    unsigned set = static_cast<unsigned>(target_line & 63U);
    uint8_t pressure = pressure_bucket(set);
    int dest = destination(trigger_class, pressure);
    if (dest < 0) continue;
    int accepted = prefetch_line(target_line << 6, dest == 1 ? 1 : 0);
    if (!accepted) continue;
    remember_request(target_line);
    ++issued;
    if (dest == 1) {
      int pslot = -1;
      for (int j = 0; j < PENDING; ++j)
        if (!pending[j].valid || event_number - pending[j].event > 4096) {
          pslot = j;
          break;
        }
      if (pslot < 0) {
        pslot = 0;
        for (int j = 1; j < PENDING; ++j)
          if (pending[j].event < pending[pslot].event) pslot = j;
      }
      pending[pslot].line = target_line;
      pending[pslot].event = event_number;
      pending[pslot].trigger_class = trigger_class;
      pending[pslot].pressure = pressure;
      pending[pslot].valid = true;
    }
  }

  HistoryEntry &h = history[history_cursor++ % PAGE_HISTORY];
  h.page = page;
  h.event = event_number;
  h.key = key;
  h.offset = offset;
  h.valid = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  uint64_t line = addr >> 6;
  if (evicted_addr != 0) {
    uint64_t evicted_line = evicted_addr >> 6;
    for (int i = 0; i < SPONSORS; ++i) {
      SponsorEntry &s = sponsors[i];
      if (s.valid && s.target_live && s.target_line == evicted_line)
        finish_target(s, false);
    }
  }
  if (!prefetch) return;
  int pslot = find_pending(line);
  if (pslot < 0) return;
  PendingEntry p = pending[pslot];
  pending[pslot].valid = false;
  add_sponsor(line, evicted_addr, p, static_cast<unsigned>(set));
}