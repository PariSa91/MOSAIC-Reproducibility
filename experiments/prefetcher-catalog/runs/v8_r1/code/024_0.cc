#include "pf_api.h"

#define ROLE_WINDOW 128

namespace {
constexpr int DIR_SETS = 32;
constexpr int DIR_WAYS = 4;
constexpr int ASSOC_WAYS = 4;
constexpr int RECENT_PAGES = 8;
constexpr int OUTCOME_ENTRIES = 256;

struct Association {
  uint64_t destination;
  uint32_t last_episode;
  uint8_t support;
  uint8_t valid;
};

struct PageEntry {
  uint64_t page;
  uint64_t recent_offsets;
  uint8_t offset_count[64];
  Association associations[ASSOC_WAYS];
  uint64_t last_used;
  uint32_t recent_epoch;
  uint8_t valid;
};

struct RecentPage {
  uint64_t page;
  uint64_t last_touch;
  uint8_t valid;
};

// flags: bit 0 = suppress duplicate requests, bit 1 = prefetched L1 line
struct OutcomeEntry {
  uint64_t line;
  uint64_t cooldown_until;
  uint8_t flags;
};

PageEntry directory[DIR_SETS][DIR_WAYS];
RecentPage recent[RECENT_PAGES];
OutcomeEntry outcomes[OUTCOME_ENTRIES];
uint64_t load_clock;
uint32_t episode;
int support_floor;

uint32_t hash_page(uint64_t page) {
  page ^= page >> 17;
  page ^= page >> 31;
  page ^= page >> 43;
  page *= 0x9e3779b97f4a7c15ULL;
  page ^= page >> 29;
  return static_cast<uint32_t>(page);
}

int directory_set(uint64_t page) {
  return static_cast<int>(hash_page(page) & (DIR_SETS - 1));
}

PageEntry *find_page(uint64_t page) {
  PageEntry *set = directory[directory_set(page)];
  for (int way = 0; way < DIR_WAYS; ++way)
    if (set[way].valid && set[way].page == page)
      return &set[way];
  return nullptr;
}

PageEntry *get_page(uint64_t page) {
  PageEntry *set = directory[directory_set(page)];
  PageEntry *victim = &set[0];
  for (int way = 0; way < DIR_WAYS; ++way) {
    if (set[way].valid && set[way].page == page) {
      set[way].last_used = load_clock;
      return &set[way];
    }
    if (!set[way].valid) {
      victim = &set[way];
      break;
    }
    if (set[way].last_used < victim->last_used)
      victim = &set[way];
  }
  memset(victim, 0, sizeof(*victim));
  victim->valid = 1;
  victim->page = page;
  victim->last_used = load_clock;
  return victim;
}

int outcome_index(uint64_t line) {
  uint64_t x = line ^ (line >> 19) ^ (line >> 37);
  return static_cast<int>(x & (OUTCOME_ENTRIES - 1));
}

OutcomeEntry *find_outcome(uint64_t line) {
  OutcomeEntry &entry = outcomes[outcome_index(line)];
  return entry.line == line && entry.flags != 0 ? &entry : nullptr;
}

void add_association(PageEntry &source, uint64_t destination) {
  int slot = -1;
  for (int i = 0; i < ASSOC_WAYS; ++i) {
    Association &a = source.associations[i];
    if (a.valid && a.destination == destination) {
      slot = i;
      break;
    }
    if (!a.valid && slot < 0)
      slot = i;
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < ASSOC_WAYS; ++i)
      if (source.associations[i].support < source.associations[slot].support)
        slot = i;
    memset(&source.associations[slot], 0, sizeof(Association));
  }

  Association &a = source.associations[slot];
  if (!a.valid || a.destination != destination) {
    a.destination = destination;
    a.support = 0;
    a.last_episode = 0;
    a.valid = 1;
  }
  if (a.last_episode != episode) {
    if (a.support < 15)
      ++a.support;
    a.last_episode = episode;
  }
}

void age_statistics() {
  for (int s = 0; s < DIR_SETS; ++s) {
    for (int w = 0; w < DIR_WAYS; ++w) {
      PageEntry &p = directory[s][w];
      if (!p.valid)
        continue;
      for (int o = 0; o < 64; ++o)
        p.offset_count[o] >>= 1;
      for (int a = 0; a < ASSOC_WAYS; ++a)
        if (p.associations[a].valid && p.associations[a].support > 1)
          --p.associations[a].support;
    }
  }
}

void record_outcome(uint64_t line, bool useful) {
  OutcomeEntry &entry = outcomes[outcome_index(line)];
  if (useful) {
    if (support_floor > 2)
      --support_floor;
  } else if (support_floor < 5) {
    ++support_floor;
  }
  if (entry.line == line)
    entry.flags &= static_cast<uint8_t>(~2u);
}

void remember_recent(uint64_t page) {
  int found = -1;
  int replace = 0;
  uint64_t oldest = UINT64_MAX;
  for (int i = 0; i < RECENT_PAGES; ++i) {
    if (recent[i].valid && recent[i].page == page) {
      found = i;
      break;
    }
    if (!recent[i].valid) {
      replace = i;
      oldest = 0;
    } else if (oldest != 0 && recent[i].last_touch < oldest) {
      oldest = recent[i].last_touch;
      replace = i;
    }
  }
  if (found < 0)
    found = replace;
  recent[found].page = page;
  recent[found].last_touch = load_clock;
  recent[found].valid = 1;
}
}

void pf_init() {
  memset(directory, 0, sizeof(directory));
  memset(recent, 0, sizeof(recent));
  memset(outcomes, 0, sizeof(outcomes));
  load_clock = 0;
  episode = 1;
  support_floor = 2;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++load_clock;
  episode = static_cast<uint32_t>(load_clock / ROLE_WINDOW) + 1;

  const uint64_t line = addr >> 6;
  const uint64_t page = line >> 6;
  const int offset = static_cast<int>(line & 63);
  const uint32_t epoch = episode;

  OutcomeEntry &demand_outcome = outcomes[outcome_index(line)];
  if (useful_prefetch)
    record_outcome(line, true);
  if (demand_outcome.line == line)
    demand_outcome.flags = 0;

  if ((load_clock % (static_cast<uint64_t>(ROLE_WINDOW) * 16)) == 0)
    age_statistics();

  PageEntry *current = get_page(page);
  if (current->recent_epoch != epoch) {
    current->recent_epoch = epoch;
    current->recent_offsets = 0;
  }
  current->recent_offsets |= uint64_t(1) << offset;
  if (current->offset_count[offset] < 15)
    ++current->offset_count[offset];

  // Recent co-activity trains directional page-role links, once per episode.
  for (int i = 0; i < RECENT_PAGES; ++i) {
    if (!recent[i].valid || recent[i].page == page ||
        load_clock - recent[i].last_touch > ROLE_WINDOW)
      continue;
    PageEntry *source = find_page(recent[i].page);
    if (source)
      add_association(*source, page);
  }

  int best_offset = -1;
  int best_count = -1;
  int best_support = 0;
  int best_score = -1;
  uint64_t best_destination = 0;

  // The current page is the query key; associations, not PC or delta, nominate pages.
  for (int i = 0; i < ASSOC_WAYS; ++i) {
    const Association &a = current->associations[i];
    if (!a.valid || a.support < support_floor)
      continue;
    PageEntry *destination = find_page(a.destination);
    if (!destination)
      continue;
    const uint64_t recent_mask = destination->recent_epoch == epoch
                                     ? destination->recent_offsets
                                     : 0;
    int candidate_offset = -1;
    int candidate_count = 1;
    for (int o = 0; o < 64; ++o) {
      if (recent_mask & (uint64_t(1) << o))
        continue;
      const int count = destination->offset_count[o];
      if (count > candidate_count) {
        candidate_count = count;
        candidate_offset = o;
      }
    }
    if (candidate_offset < 0)
      continue;
    const int score = static_cast<int>(a.support) * (candidate_count + 1);
    if (score > best_score) {
      best_score = score;
      best_offset = candidate_offset;
      best_count = candidate_count;
      best_support = a.support;
      best_destination = a.destination;
    }
  }

  if (best_offset >= 0) {
    const uint64_t target_line = (best_destination << 6) | static_cast<uint64_t>(best_offset);
    OutcomeEntry &entry = outcomes[outcome_index(target_line)];
    if (!(entry.line == target_line && (entry.flags & 1u) &&
          load_clock < entry.cooldown_until)) {
      const bool strong = best_support >= support_floor + 1 && best_count >= 4;
      const int fill_l1 = (!cache_hit && strong) ? 1 : 0;
      const int accepted = prefetch_line(target_line << 6, fill_l1);
      entry.line = target_line;
      entry.cooldown_until = load_clock + (accepted ? ROLE_WINDOW : 8);
      entry.flags = static_cast<uint8_t>((entry.flags & 2u) | 1u);
    }
  }

  remember_recent(page);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    OutcomeEntry *old = find_outcome(evicted_line);
    if (old && (old->flags & 2u)) {
      record_outcome(evicted_line, false);
      old->flags &= static_cast<uint8_t>(~2u);
    }
  }
  if (prefetch) {
    const uint64_t line = addr >> 6;
    OutcomeEntry &entry = outcomes[outcome_index(line)];
    if (entry.line != line) {
      entry.line = line;
      entry.cooldown_until = 0;
      entry.flags = 0;
    }
    entry.flags |= 2u;
  }
}