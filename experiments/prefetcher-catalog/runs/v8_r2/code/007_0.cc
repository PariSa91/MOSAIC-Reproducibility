#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int WAYS = 12;
constexpr int PRESSURE_GROUPS = 4;
constexpr int PAGE_ENTRIES = 128;
constexpr int CANDIDATE_BUCKETS = 512;
constexpr int CANDIDATE_WAYS = 2;
constexpr int RECENT_REQUEST_BUCKETS = 128;
constexpr int RECENT_REQUEST_WAYS = 2;
#define STRONG_SUPPORT_FOR_L1 5
#define SOURCE_CONTEXT_WINDOW 2

struct CandidateEntry {
  uint16_t key;
  uint16_t stamp;
  uint8_t valid;
  uint8_t candidate[4];
  uint8_t count[4];
};

struct PageState {
  uint64_t page_tag;
  uint32_t stamp;
  uint16_t history[4];
  uint8_t history_count;
  uint8_t history_next;
  uint8_t recent[8];
  uint8_t recent_valid;
  uint8_t recent_next;
  uint8_t valid;
};

uint8_t pressure[PRESSURE_GROUPS];
uint32_t pressure_events;
uint32_t load_count;
uint32_t page_clock;
uint16_t candidate_clock;
uint16_t request_clock;
CandidateEntry candidates[CANDIDATE_BUCKETS * CANDIDATE_WAYS];
PageState pages[PAGE_ENTRIES];
uint64_t resident_lines[NUM_SETS * WAYS];
uint8_t resident_valid[NUM_SETS * WAYS];
uint64_t requested_lines[RECENT_REQUEST_BUCKETS * RECENT_REQUEST_WAYS];
uint16_t requested_stamp[RECENT_REQUEST_BUCKETS * RECENT_REQUEST_WAYS];
uint8_t requested_valid[RECENT_REQUEST_BUCKETS * RECENT_REQUEST_WAYS];

void update_pressure(int set, int weight) {
  const int group = (set & 63) >> 4;
  const int value = static_cast<int>(pressure[group]) + weight;
  pressure[group] = static_cast<uint8_t>(value > 255 ? 255 : value);
  ++pressure_events;
  if ((pressure_events & 127U) == 0) {
    for (int i = 0; i < PRESSURE_GROUPS; ++i) {
      if (pressure[i] != 0) --pressure[i];
    }
  }
}

uint8_t current_signature() {
  uint8_t signature = 0;
  for (int i = 0; i < PRESSURE_GROUPS; ++i) {
    const uint8_t value = pressure[i];
    const uint8_t level = value < 3 ? 0 : (value < 10 ? 1 : (value < 24 ? 2 : 3));
    signature = static_cast<uint8_t>(signature | (level << (2 * i)));
  }
  return signature;
}

int total_pressure() {
  int sum = 0;
  for (int i = 0; i < PRESSURE_GROUPS; ++i) sum += pressure[i];
  return sum;
}

CandidateEntry& get_candidate_entry(uint16_t key, bool create) {
  const uint32_t mixed = static_cast<uint32_t>(key) * 2654435761U;
  const int bucket = static_cast<int>((mixed >> 23) & (CANDIDATE_BUCKETS - 1));
  int replace = bucket * CANDIDATE_WAYS;
  for (int w = 0; w < CANDIDATE_WAYS; ++w) {
    CandidateEntry& e = candidates[bucket * CANDIDATE_WAYS + w];
    if (e.valid && e.key == key) {
      e.stamp = candidate_clock;
      return e;
    }
    if (!e.valid) replace = bucket * CANDIDATE_WAYS + w;
    else if (candidates[replace].valid) {
      const uint16_t age_new = static_cast<uint16_t>(candidate_clock - e.stamp);
      const uint16_t age_old = static_cast<uint16_t>(candidate_clock - candidates[replace].stamp);
      if (age_new > age_old) replace = bucket * CANDIDATE_WAYS + w;
    }
  }
  CandidateEntry& e = candidates[replace];
  if (!create) return e;
  memset(&e, 0, sizeof(e));
  e.valid = 1;
  e.key = key;
  e.stamp = candidate_clock;
  memset(e.candidate, 0xff, sizeof(e.candidate));
  return e;
}

void train_candidate(uint16_t key, uint8_t target) {
  CandidateEntry& e = get_candidate_entry(key, true);
  for (int i = 0; i < 4; ++i) {
    if (e.count[i] != 0 && e.candidate[i] == target) {
      if (e.count[i] < 7) ++e.count[i];
      return;
    }
  }
  for (int i = 0; i < 4; ++i) {
    if (e.count[i] == 0) {
      e.candidate[i] = target;
      e.count[i] = 1;
      return;
    }
  }
  // Four-counter Misra-Gries replacement suppresses one-off co-occurrences.
  for (int i = 0; i < 4; ++i) {
    --e.count[i];
    if (e.count[i] == 0) e.candidate[i] = 0xff;
  }
}

PageState& get_page_state(uint64_t page_tag) {
  int found = -1;
  int victim = 0;
  uint32_t greatest_age = 0;
  for (int i = 0; i < PAGE_ENTRIES; ++i) {
    PageState& p = pages[i];
    if (p.valid && p.page_tag == page_tag) {
      found = i;
      break;
    }
    const uint32_t age = page_clock - p.stamp;
    if (!p.valid) {
      victim = i;
      greatest_age = 0xffffffffU;
    } else if (greatest_age != 0xffffffffU && age > greatest_age) {
      greatest_age = age;
      victim = i;
    }
  }
  PageState& p = pages[found >= 0 ? found : victim];
  if (found < 0) {
    memset(&p, 0, sizeof(p));
    p.valid = 1;
    p.page_tag = page_tag;
  }
  p.stamp = page_clock;
  return p;
}

bool line_is_resident(uint64_t line) {
  const int set = static_cast<int>(line & 63U);
  const int base = set * WAYS;
  for (int way = 0; way < WAYS; ++way) {
    const int index = base + way;
    if (resident_valid[index] && resident_lines[index] == line) return true;
  }
  return false;
}

int request_bucket(uint64_t line) {
  const uint64_t mixed = line * 11400714819323198485ULL;
  return static_cast<int>((mixed >> 57) & (RECENT_REQUEST_BUCKETS - 1));
}

bool request_is_recent(uint64_t line) {
  const int base = request_bucket(line) * RECENT_REQUEST_WAYS;
  for (int w = 0; w < RECENT_REQUEST_WAYS; ++w) {
    const int index = base + w;
    if (requested_valid[index] && requested_lines[index] == line &&
        static_cast<uint16_t>(request_clock - requested_stamp[index]) <= 512)
      return true;
  }
  return false;
}

void remember_request(uint64_t line) {
  const int base = request_bucket(line) * RECENT_REQUEST_WAYS;
  int victim = base;
  for (int w = 0; w < RECENT_REQUEST_WAYS; ++w) {
    const int index = base + w;
    if (requested_valid[index] && requested_lines[index] == line) {
      victim = index;
      break;
    }
    if (!requested_valid[index] ||
        static_cast<uint16_t>(request_clock - requested_stamp[index]) > 512) {
      victim = index;
      break;
    }
    if (static_cast<uint16_t>(request_clock - requested_stamp[index]) >
        static_cast<uint16_t>(request_clock - requested_stamp[victim]))
      victim = index;
  }
  requested_lines[victim] = line;
  requested_stamp[victim] = request_clock;
  requested_valid[victim] = 1;
}

bool recently_accessed(const PageState& p, uint8_t offset) {
  for (int i = 0; i < 8; ++i) {
    if ((p.recent_valid & (1U << i)) && p.recent[i] == offset) return true;
  }
  return false;
}

void decay_candidates() {
  for (int i = 0; i < CANDIDATE_BUCKETS * CANDIDATE_WAYS; ++i) {
    CandidateEntry& e = candidates[i];
    if (!e.valid) continue;
    for (int j = 0; j < 4; ++j) {
      if (e.count[j] != 0) {
        --e.count[j];
        if (e.count[j] == 0) e.candidate[j] = 0xff;
      }
    }
  }
}
}

void pf_init() {
  memset(pressure, 0, sizeof(pressure));
  pressure_events = 0;
  load_count = 0;
  page_clock = 0;
  candidate_clock = 0;
  request_clock = 0;
  memset(candidates, 0, sizeof(candidates));
  memset(pages, 0, sizeof(pages));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(requested_lines, 0, sizeof(requested_lines));
  memset(requested_stamp, 0, sizeof(requested_stamp));
  memset(requested_valid, 0, sizeof(requested_valid));
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)useful_prefetch;
  (void)type;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63U);
  const int set = static_cast<int>(line & 63U);

  ++load_count;
  ++page_clock;
  ++candidate_clock;
  ++request_clock;
  update_pressure(set, cache_hit ? 1 : 4);
  if ((load_count & 2047U) == 0) decay_candidates();

  // A demand access makes a previous request for this line no longer pending.
  const int req_base = request_bucket(line) * RECENT_REQUEST_WAYS;
  for (int w = 0; w < RECENT_REQUEST_WAYS; ++w) {
    const int index = req_base + w;
    if (requested_valid[index] && requested_lines[index] == line)
      requested_valid[index] = 0;
  }

  const uint8_t signature = current_signature();
  PageState& page = get_page_state(page_tag);

  // Train from the nearest prior contexts; distant co-occurrences are weaker evidence.
  uint16_t seen_keys[4];
  int seen_count = 0;
  const int context_limit = std::min(static_cast<int>(page.history_count), SOURCE_CONTEXT_WINDOW);
  for (int distance = 1; distance <= context_limit; ++distance) {
    const int history_index = (static_cast<int>(page.history_next) + 4 - distance) & 3;
    const uint16_t source_key = page.history[history_index];
    const uint8_t source_offset = static_cast<uint8_t>(source_key & 63U);
    if (source_offset == offset) continue;
    bool duplicate = false;
    for (int j = 0; j < seen_count; ++j) {
      if (seen_keys[j] == source_key) duplicate = true;
    }
    if (duplicate) continue;
    seen_keys[seen_count++] = source_key;
    train_candidate(source_key, offset);
  }

  // Query the learned context/offset row; issue at most one page-local candidate.
  const uint16_t key = static_cast<uint16_t>((static_cast<uint16_t>(signature) << 6) | offset);
  CandidateEntry& e = get_candidate_entry(key, false);
  if (e.valid && e.key == key) {
    int best = -1;
    for (int i = 0; i < 4; ++i) {
      if (e.count[i] < 3 || e.candidate[i] >= 64) continue;
      const uint8_t target = e.candidate[i];
      if (target == offset || recently_accessed(page, target)) continue;
      const uint64_t target_line = (page_tag << 6) | target;
      if (line_is_resident(target_line) || request_is_recent(target_line)) continue;
      if (best < 0 || e.count[i] > e.count[best]) best = i;
    }
    if (best >= 0) {
      const uint64_t target_line = (page_tag << 6) | e.candidate[best];
      const bool strong = e.count[best] >= STRONG_SUPPORT_FOR_L1;
      const bool high_pressure = total_pressure() >= 48;
      const int fill_l1 = (strong && !high_pressure) ? 1 : 0;
      if (prefetch_line(target_line << 6, fill_l1) != 0)
        remember_request(target_line);
    }
  }

  page.history[page.history_next] = key;
  page.history_next = static_cast<uint8_t>((page.history_next + 1) & 3U);
  if (page.history_count < 4) ++page.history_count;
  page.recent[page.recent_next] = offset;
  page.recent_valid = static_cast<uint8_t>(page.recent_valid | (1U << page.recent_next));
  page.recent_next = static_cast<uint8_t>((page.recent_next + 1) & 7U);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)prefetch;
  (void)evicted_addr;
  const uint64_t line = addr >> 6;
  update_pressure(set, 2);
  if (set >= 0 && set < NUM_SETS && way >= 0 && way < WAYS) {
    const int index = set * WAYS + way;
    resident_lines[index] = line;
    resident_valid[index] = 1;
  }
  const int base = request_bucket(line) * RECENT_REQUEST_WAYS;
  for (int w = 0; w < RECENT_REQUEST_WAYS; ++w) {
    const int index = base + w;
    if (requested_valid[index] && requested_lines[index] == line)
      requested_valid[index] = 0;
  }
}