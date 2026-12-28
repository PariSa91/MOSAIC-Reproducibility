#include "pf_api.h"

namespace {
constexpr int PC_ENTRIES = 512;
constexpr int PAGE_BUCKETS = 128;
constexpr int PAGE_WAYS = 2;
constexpr int TARGETS_PER_KEY = 3;
constexpr int REQUEST_BUCKETS = 512;
constexpr int SETS = 64;
constexpr int WAYS = 12;
constexpr uint32_t REQUEST_LIFETIME = 512;
#define PREFETCH_SCORE_MIN 4

struct MaskEntry {
  uint64_t mask;
  uint8_t support;
  uint8_t useful;
  uint8_t valid;
};

struct PcEntry {
  uint64_t tag;
  uint64_t last_line;
  uint8_t valid;
  uint8_t have_last;
  MaskEntry masks[2];
};

struct PageState {
  uint64_t tag;
  uint32_t stamp;
  uint16_t history[4];
  uint8_t count;
  uint8_t next;
  uint8_t valid;
};

struct TargetEntry {
  uint8_t target;
  uint8_t count;
  uint8_t useful;
};

struct TargetRow {
  TargetEntry entries[TARGETS_PER_KEY];
};

// Request flags: bit 0 valid, bit 1 filled in L1.
struct RequestEntry {
  uint64_t line;
  uint64_t owner_tag;
  uint32_t stamp;
  uint16_t context_key;
  uint16_t owner_index;
  uint8_t target_offset;
  uint8_t slot;
  uint8_t kind;
  uint8_t flags;
};

PcEntry pc_table[PC_ENTRIES];
PageState page_table[PAGE_BUCKETS * PAGE_WAYS];
TargetRow target_rows[16384];
RequestEntry requests[REQUEST_BUCKETS * 2];
uint64_t resident_lines[SETS * WAYS];
uint8_t resident_valid[SETS * WAYS];
uint8_t pressure[4];
uint32_t event_clock;
uint32_t load_clock;
uint32_t pressure_events;

uint32_t mix32(uint64_t x) {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return static_cast<uint32_t>(x ^ (x >> 32));
}

int pc_index(uint64_t ip) {
  return static_cast<int>(mix32(ip) & (PC_ENTRIES - 1));
}

int page_bucket(uint64_t tag) {
  return static_cast<int>(mix32(tag) & (PAGE_BUCKETS - 1));
}

void update_pressure(int set, int weight) {
  const int group = (set & 63) >> 4;
  const int value = static_cast<int>(pressure[group]) + weight;
  pressure[group] = static_cast<uint8_t>(value > 255 ? 255 : value);
  ++pressure_events;
  if ((pressure_events & 127U) == 0) {
    for (int i = 0; i < 4; ++i)
      if (pressure[i] != 0) --pressure[i];
  }
}

uint8_t pressure_signature() {
  uint8_t sig = 0;
  for (int i = 0; i < 4; ++i) {
    const uint8_t v = pressure[i];
    const uint8_t level = v < 3 ? 0 : (v < 10 ? 1 : (v < 24 ? 2 : 3));
    sig = static_cast<uint8_t>(sig | (level << (2 * i)));
  }
  return sig;
}

int pressure_total() {
  return static_cast<int>(pressure[0]) + pressure[1] + pressure[2] + pressure[3];
}

PageState& get_page(uint64_t tag) {
  const int base = page_bucket(tag) * PAGE_WAYS;
  int victim = base;
  for (int w = 0; w < PAGE_WAYS; ++w) {
    PageState& p = page_table[base + w];
    if (p.valid && p.tag == tag) {
      p.stamp = event_clock;
      return p;
    }
    if (!p.valid || (page_table[victim].valid &&
        static_cast<uint32_t>(event_clock - p.stamp) >
        static_cast<uint32_t>(event_clock - page_table[victim].stamp)))
      victim = base + w;
  }
  PageState& p = page_table[victim];
  memset(&p, 0, sizeof(p));
  p.valid = 1;
  p.tag = tag;
  p.stamp = event_clock;
  return p;
}

void train_page_target(uint16_t key, uint8_t target) {
  TargetRow& row = target_rows[key];
  int victim = 0;
  for (int i = 0; i < TARGETS_PER_KEY; ++i) {
    TargetEntry& e = row.entries[i];
    if (e.count && e.target == target) {
      if (e.count < 7) ++e.count;
      return;
    }
    if (!e.count) {
      e.target = target;
      e.count = 1;
      e.useful = 0;
      return;
    }
    if (e.count < row.entries[victim].count) victim = i;
  }
  // Retain repeated transitions while discounting one-off co-occurrences.
  for (int i = 0; i < TARGETS_PER_KEY; ++i)
    if (row.entries[i].count) --row.entries[i].count;
  if (row.entries[victim].count == 0) {
    row.entries[victim].target = target;
    row.entries[victim].count = 1;
    row.entries[victim].useful = 0;
  }
}

int request_bucket(uint64_t line) {
  return static_cast<int>((line * 11400714819323198485ULL >> 55) & (REQUEST_BUCKETS - 1));
}

bool request_expired(const RequestEntry& r) {
  return static_cast<uint32_t>(load_clock - r.stamp) > REQUEST_LIFETIME;
}

int find_request(uint64_t line) {
  const int base = request_bucket(line) * 2;
  for (int w = 0; w < 2; ++w) {
    RequestEntry& r = requests[base + w];
    if ((r.flags & 1U) && request_expired(r)) r.flags = 0;
    if ((r.flags & 1U) && r.line == line) return base + w;
  }
  return -1;
}

bool line_is_requested(uint64_t line) {
  return find_request(line) >= 0;
}

void remember_request(uint64_t line, uint8_t kind, int owner_index,
                      uint64_t owner_tag, int slot, uint16_t context_key,
                      uint8_t target_offset) {
  const int base = request_bucket(line) * 2;
  int victim = base;
  for (int w = 0; w < 2; ++w) {
    const int i = base + w;
    RequestEntry& r = requests[i];
    if ((r.flags & 1U) && request_expired(r)) r.flags = 0;
    if ((r.flags & 1U) && r.line == line) {
      victim = i;
      break;
    }
    if (!(r.flags & 1U)) {
      victim = i;
      break;
    }
    if (static_cast<uint32_t>(load_clock - r.stamp) >
        static_cast<uint32_t>(load_clock - requests[victim].stamp)) victim = i;
  }
  RequestEntry& r = requests[victim];
  r.line = line;
  r.stamp = load_clock;
  r.kind = kind;
  r.owner_index = static_cast<uint16_t>(owner_index);
  r.owner_tag = owner_tag;
  r.slot = static_cast<uint8_t>(slot);
  r.context_key = context_key;
  r.target_offset = target_offset;
  r.flags = 1U;
}

bool line_is_resident(uint64_t line) {
  const int base = static_cast<int>(line & 63U) * WAYS;
  for (int w = 0; w < WAYS; ++w)
    if (resident_valid[base + w] && resident_lines[base + w] == line) return true;
  return false;
}

void credit_request(RequestEntry& r) {
  if (r.kind == 1 && r.owner_index < PC_ENTRIES) {
    PcEntry& p = pc_table[r.owner_index];
    if (p.valid && p.tag == r.owner_tag && r.slot < 2) {
      MaskEntry& m = p.masks[r.slot];
      if (m.valid && m.useful < 15) ++m.useful;
    }
  } else if (r.kind == 2 && r.context_key < 16384 && r.target_offset < 64) {
    TargetRow& row = target_rows[r.context_key];
    for (int i = 0; i < TARGETS_PER_KEY; ++i) {
      TargetEntry& e = row.entries[i];
      if (e.count && e.target == r.target_offset && e.useful < 15) {
        ++e.useful;
        break;
      }
    }
  }
}
}

void pf_init() {
  memset(pc_table, 0, sizeof(pc_table));
  memset(page_table, 0, sizeof(page_table));
  memset(target_rows, 0, sizeof(target_rows));
  for (int i = 0; i < 16384; ++i)
    for (int j = 0; j < TARGETS_PER_KEY; ++j)
      target_rows[i].entries[j].target = 0xff;
  memset(requests, 0, sizeof(requests));
  memset(resident_lines, 0, sizeof(resident_lines));
  memset(resident_valid, 0, sizeof(resident_valid));
  memset(pressure, 0, sizeof(pressure));
  event_clock = 0;
  load_clock = 0;
  pressure_events = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  const uint64_t page_tag = line >> 6;
  const uint8_t offset = static_cast<uint8_t>(line & 63U);
  ++load_clock;
  ++event_clock;
  update_pressure(static_cast<int>(line & 63U), cache_hit ? 1 : 4);

  const int matched = find_request(line);
  if (matched >= 0) {
    RequestEntry& r = requests[matched];
    // A later demand validates the predicted target even when it was prefetched only to L2.
    credit_request(r);
    r.flags = 0;
  }

  const uint8_t sig = pressure_signature();
  const uint16_t context_key = static_cast<uint16_t>((sig << 6) | offset);
  PageState& page = get_page(page_tag);

  // Learn same-page offset transitions from the recent source contexts.
  for (int i = 0; i < page.count; ++i) {
    const uint16_t source = page.history[i];
    if ((source & 63U) == offset) continue;
    bool duplicate = false;
    for (int j = 0; j < i; ++j)
      if (page.history[j] == source) duplicate = true;
    if (!duplicate) train_page_target(source, offset);
  }

  PcEntry& pc = pc_table[pc_index(ip)];
  if (!pc.valid || pc.tag != ip) {
    memset(&pc, 0, sizeof(pc));
    pc.valid = 1;
    pc.tag = ip;
  }
  if (pc.have_last && pc.last_line != line) {
    const uint64_t mask = pc.last_line ^ line;
    int found = -1;
    for (int i = 0; i < 2; ++i)
      if (pc.masks[i].valid && pc.masks[i].mask == mask) found = i;
    if (found >= 0) {
      if (pc.masks[found].support < 15) ++pc.masks[found].support;
    } else {
      int victim = !pc.masks[0].valid ? 0 : (!pc.masks[1].valid ? 1 :
          (pc.masks[0].support <= pc.masks[1].support ? 0 : 1));
      if (!pc.masks[victim].valid || pc.masks[victim].support <= 1) {
        pc.masks[victim].mask = mask;
        pc.masks[victim].support = 1;
        pc.masks[victim].useful = 0;
        pc.masks[victim].valid = 1;
      } else {
        --pc.masks[victim].support;
      }
    }
  }

  uint64_t candidates[2];
  int scores[2] = {0, 0};
  uint8_t kinds[2] = {0, 0};
  int slots[2] = {-1, -1};
  uint8_t target_offsets[2] = {0, 0};
  candidates[0] = 0;
  candidates[1] = 0;

  // Candidate from the pressure-context/page-transition model.
  TargetRow& row = target_rows[context_key];
  int best_target = -1;
  for (int i = 0; i < TARGETS_PER_KEY; ++i) {
    const TargetEntry& e = row.entries[i];
    if (e.count < 2 || e.target >= 64 || e.target == offset) continue;
    const uint64_t target_line = (page_tag << 6) | e.target;
    if (line_is_resident(target_line) || line_is_requested(target_line)) continue;
    const int score = 2 * static_cast<int>(e.count) + static_cast<int>(e.useful);
    if (score > scores[0]) {
      scores[0] = score;
      best_target = i;
    }
  }
  if (best_target >= 0) {
    target_offsets[0] = row.entries[best_target].target;
    candidates[0] = (page_tag << 6) | target_offsets[0];
    kinds[0] = 2;
    slots[0] = best_target;
  }

  // Candidate from the recurring PC-local XOR relation.
  int best_mask = -1;
  for (int i = 0; i < 2; ++i) {
    const MaskEntry& m = pc.masks[i];
    if (!m.valid || m.support < 2) continue;
    const uint64_t target_line = line ^ m.mask;
    if (target_line == line || line_is_resident(target_line) || line_is_requested(target_line)) continue;
    const int score = 2 * static_cast<int>(m.support) + static_cast<int>(m.useful);
    if (score > scores[1]) {
      scores[1] = score;
      best_mask = i;
    }
  }
  if (best_mask >= 0) {
    candidates[1] = line ^ pc.masks[best_mask].mask;
    kinds[1] = 1;
    slots[1] = best_mask;
  }

  int chosen = -1;
  int chosen_score = -1;
  for (int i = 0; i < 2; ++i) {
    if (!kinds[i]) continue;
    int score = scores[i];
    if (kinds[0] && kinds[1] && candidates[0] == candidates[1]) score += 3;
    // Under higher pressure, modestly favor stronger evidence rather than
    // suppressing either predictor family outright.
    if (pressure_total() >= 48 && score > 0) --score;
    if (score > chosen_score) {
      chosen = i;
      chosen_score = score;
    }
  }

  if (chosen >= 0 && chosen_score >= PREFETCH_SCORE_MIN) {
    const uint64_t target = candidates[chosen];
    if (!line_is_resident(target) && !line_is_requested(target)) {
      const bool strong = chosen_score >= 7;
      const bool low_pressure = pressure_total() < 48;
      bool demand_validated = false;
      if (kinds[chosen] == 2 && slots[chosen] >= 0 && slots[chosen] < TARGETS_PER_KEY)
        demand_validated = row.entries[slots[chosen]].useful != 0;
      else if (kinds[chosen] == 1 && slots[chosen] >= 0 && slots[chosen] < 2)
        demand_validated = pc.masks[slots[chosen]].useful != 0;
      const int fill_l1 = (strong && low_pressure && demand_validated) ? 1 : 0;
      if (prefetch_line(target << 6, fill_l1) != 0) {
        const uint64_t owner_tag = (kinds[chosen] == 1) ? pc.tag : page_tag;
        remember_request(target, kinds[chosen],
                         kinds[chosen] == 1 ? pc_index(ip) : 0,
                         owner_tag, slots[chosen],
                         kinds[chosen] == 2 ? context_key : 0,
                         kinds[chosen] == 2 ? target_offsets[chosen] : 0);
      }
    }
  }

  pc.last_line = line;
  pc.have_last = 1;
  page.history[page.next] = context_key;
  page.next = static_cast<uint8_t>((page.next + 1) & 3U);
  if (page.count < 4) ++page.count;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)prefetch;
  const uint64_t line = addr >> 6;
  update_pressure(set, 2);
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const int old_req = find_request(evicted_line);
    if (old_req >= 0) requests[old_req].flags = 0;
    const int old_set = static_cast<int>(evicted_line & 63U);
    for (int w = 0; w < WAYS; ++w) {
      const int i = old_set * WAYS + w;
      if (resident_valid[i] && resident_lines[i] == evicted_line)
        resident_valid[i] = 0;
    }
  }
  if (set >= 0 && set < SETS && way >= 0 && way < WAYS) {
    const int i = set * WAYS + way;
    resident_lines[i] = line;
    resident_valid[i] = 1;
  }
  const int req = find_request(line);
  if (req >= 0) requests[req].flags = static_cast<uint8_t>(requests[req].flags | 2U);
}