#include "pf_api.h"

namespace {

// A behavioral parameter: the maximum number of load events considered when
// learning an ordered cross-page offset relationship.
static const int LEARN_WINDOW = 16;
static const int HISTORY_SIZE = 32;
static const int ACTIVE_PAGES = 16;
static const int TRACK_ENTRIES = 256;

struct Relation {
  uint8_t count;
  uint8_t mean_lag;
  uint16_t last_pair;
};
static Relation relations[64 * 64];

struct HistoryEntry {
  uint64_t page;
  uint32_t event;
  uint8_t offset;
  uint8_t valid;
};
static HistoryEntry history[HISTORY_SIZE];
static unsigned history_head;

struct PageRecord {
  uint64_t page;
  uint64_t seen_offsets;
  uint32_t last_event;
  uint8_t valid;
};
static PageRecord pages[ACTIVE_PAGES];

struct TrackEntry {
  uint64_t line;
  uint32_t issue_event;
  uint32_t fill_event;
  uint8_t valid;
  uint8_t filled;
  uint8_t used;
  uint8_t l1;
};
static TrackEntry tracks[TRACK_ENTRIES];

static uint32_t event_count;
static uint8_t arrival_events;
static uint8_t use_gap_events;
static uint8_t waste_score;

static uint16_t pair_signature(uint64_t a, uint64_t b) {
  uint64_t x = a + 0x9e3779b97f4a7c15ULL;
  x ^= b + 0x517cc1b727220a95ULL + (x << 6) + (x >> 2);
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  return static_cast<uint16_t>(x ^ (x >> 16));
}

static int find_track(uint64_t line) {
  for (int i = 0; i < TRACK_ENTRIES; ++i)
    if (tracks[i].valid && tracks[i].line == line) return i;
  return -1;
}

static int allocate_track(uint64_t line) {
  int oldest = 0;
  uint32_t greatest_age = 0;
  for (int i = 0; i < TRACK_ENTRIES; ++i) {
    if (!tracks[i].valid) return i;
    uint32_t age = event_count - tracks[i].issue_event;
    if (age >= greatest_age) {
      greatest_age = age;
      oldest = i;
    }
  }
  return oldest;
}

static int find_page(uint64_t page) {
  for (int i = 0; i < ACTIVE_PAGES; ++i)
    if (pages[i].valid && pages[i].page == page) return i;
  return -1;
}

static int get_page(uint64_t page) {
  int idx = find_page(page);
  if (idx >= 0) return idx;
  int victim = 0;
  uint32_t greatest_age = 0;
  for (int i = 0; i < ACTIVE_PAGES; ++i) {
    if (!pages[i].valid) return i;
    uint32_t age = event_count - pages[i].last_event;
    if (age >= greatest_age) {
      greatest_age = age;
      victim = i;
    }
  }
  pages[victim].page = page;
  pages[victim].seen_offsets = 0;
  pages[victim].last_event = event_count;
  pages[victim].valid = 1;
  return victim;
}

static void train_relation(uint8_t from, uint8_t to, uint64_t from_page,
                           uint64_t to_page, uint32_t lag) {
  Relation &r = relations[(static_cast<unsigned>(from) << 6) | to];
  uint16_t sig = pair_signature(from_page, to_page);
  if (sig == r.last_pair) return;
  r.last_pair = sig;
  uint8_t sample = static_cast<uint8_t>(lag > 255 ? 255 : lag);
  if (r.count == 0) {
    r.mean_lag = sample;
    r.count = 1;
  } else {
    int next = (static_cast<int>(r.mean_lag) * 3 + sample + 2) / 4;
    r.mean_lag = static_cast<uint8_t>(next > 255 ? 255 : next);
    if (r.count != 255) ++r.count;
  }
}

static bool recently_requested(uint64_t line) {
  int i = find_track(line);
  return i >= 0 && (event_count - tracks[i].issue_event) < 48;
}

static bool issue_candidate(uint64_t line, bool to_l1) {
  if (recently_requested(line)) return false;
  int accepted = prefetch_line(line << 6, to_l1 ? 1 : 0);
  if (!accepted) return false;
  int slot = allocate_track(line);
  tracks[slot].line = line;
  tracks[slot].issue_event = event_count;
  tracks[slot].fill_event = 0;
  tracks[slot].valid = 1;
  tracks[slot].filled = 0;
  tracks[slot].used = 0;
  tracks[slot].l1 = to_l1 ? 1 : 0;
  return true;
}

} // namespace

void pf_init() {
  memset(relations, 0, sizeof(relations));
  memset(history, 0, sizeof(history));
  memset(pages, 0, sizeof(pages));
  memset(tracks, 0, sizeof(tracks));
  history_head = 0;
  event_count = 0;
  arrival_events = 3;
  use_gap_events = 0;
  waste_score = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  ++event_count;

  uint64_t line = addr >> 6;
  uint64_t page = line >> 6;
  uint8_t offset = static_cast<uint8_t>(line & 63);

  if (useful_prefetch) {
    int ti = find_track(line);
    if (ti >= 0 && tracks[ti].filled && !tracks[ti].used) {
      uint32_t gap = event_count - tracks[ti].fill_event;
      use_gap_events = static_cast<uint8_t>(gap > 255 ? 255 : gap);
      tracks[ti].used = 1;
      waste_score = waste_score > 4 ? static_cast<uint8_t>(waste_score - 4) : 0;
    }
  }

  // Each observed load contributes ordered, short-window evidence. The page
  // pair is part of the evidence check, not the prediction key.
  for (int i = 0; i < HISTORY_SIZE; ++i) {
    if (!history[i].valid || history[i].page == page) continue;
    uint32_t lag = event_count - history[i].event;
    if (lag > 0 && lag <= LEARN_WINDOW)
      train_relation(history[i].offset, offset, history[i].page, page, lag);
  }

  // Rank learned target offsets for this source offset, then try the most
  // recently active pages that have not yet demanded that target offset.
  int issued = 0;
  bool considered[64] = {};
  const int min_confidence = 2;
  const int lead_limit = 6 + (use_gap_events < 12 ? (12 - use_gap_events) / 2 : 0);
  for (int attempt = 0; attempt < 2 && issued < 2; ++attempt) {
    int best_offset = -1;
    int best_score = -1;
    for (int q = 0; q < 64; ++q) {
      if (considered[q]) continue;
      const Relation &r = relations[(static_cast<unsigned>(offset) << 6) | q];
      if (r.count < min_confidence || r.mean_lag < arrival_events) continue;
      int score = static_cast<int>(r.count) * 4 - static_cast<int>(r.mean_lag) / 16;
      if (score > best_score) {
        best_score = score;
        best_offset = q;
      }
    }
    if (best_offset < 0) break;
    considered[best_offset] = true;

    const Relation &r = relations[(static_cast<unsigned>(offset) << 6) | best_offset];
    int target_page_idx = -1;
    uint32_t freshest_age = 0xffffffffu;
    for (int p = 0; p < ACTIVE_PAGES; ++p) {
      if (!pages[p].valid || pages[p].page == page) continue;
      uint32_t age = event_count - pages[p].last_event;
      if (age > 64 || (pages[p].seen_offsets & (1ULL << best_offset))) continue;
      if (age < freshest_age) {
        freshest_age = age;
        target_page_idx = p;
      }
    }
    if (target_page_idx < 0) continue;

    uint64_t candidate_line = (pages[target_page_idx].page << 6) | static_cast<uint64_t>(best_offset);
    int slack = static_cast<int>(r.mean_lag) - static_cast<int>(arrival_events);
    bool high_confidence = r.count >= 3 && waste_score < 220;
    bool to_l1 = high_confidence && slack <= lead_limit;
    if (issue_candidate(candidate_line, to_l1)) ++issued;
  }

  int pi = get_page(page);
  pages[pi].seen_offsets |= (1ULL << offset);
  pages[pi].last_event = event_count;

  history[history_head].page = page;
  history[history_head].event = event_count;
  history[history_head].offset = offset;
  history[history_head].valid = 1;
  history_head = (history_head + 1) % HISTORY_SIZE;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  uint64_t line = addr >> 6;
  if (prefetch) {
    int ti = find_track(line);
    if (ti >= 0) {
      uint32_t latency = event_count - tracks[ti].issue_event;
      uint8_t sample = static_cast<uint8_t>(latency > 255 ? 255 : latency);
      arrival_events = static_cast<uint8_t>((static_cast<unsigned>(arrival_events) * 3 + sample + 2) / 4);
      if (arrival_events == 0) arrival_events = 1;
      tracks[ti].filled = 1;
      tracks[ti].fill_event = event_count;
    }
  }
  if (evicted_addr != 0) {
    int old = find_track(evicted_addr >> 6);
    if (old >= 0 && tracks[old].filled && !tracks[old].used) {
      waste_score = waste_score > 247 ? 255 : static_cast<uint8_t>(waste_score + 8);
      tracks[old].valid = 0;
    }
  }
}