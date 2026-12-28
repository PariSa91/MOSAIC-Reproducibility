#include "pf_api.h"

namespace {
static const int ROLE_COUNT = 64;
static const int TRACK_COUNT = 512;
static const int OBS_WINDOW = 24;
static const int LEARN_FOR_L2 = 2;
static const int LEARN_FOR_L1 = 4;

struct Role {
  uint64_t ip;
  uint64_t candidates;
  uint64_t labeled;
  uint32_t generation;
  uint32_t stamp;
  uint16_t window;
  uint8_t anchor;
  uint8_t valid;
};

// State is kept separately from Role to keep the associative role table compact.
Role roles[ROLE_COUNT];
uint8_t learned[ROLE_COUNT][64];
uint8_t useful[ROLE_COUNT][64];
uint8_t unused[ROLE_COUNT][64];
uint8_t attempts[ROLE_COUNT][64];

// Direct-mapped bookkeeping for requests and recently demanded targets.
uint64_t tracked_line[TRACK_COUNT];
uint32_t tracked_generation[TRACK_COUNT];
uint32_t tracked_expiry[TRACK_COUNT];
uint8_t tracked_role[TRACK_COUNT];
uint8_t tracked_target[TRACK_COUNT];
uint8_t tracked_state[TRACK_COUNT]; // 1=L2 request, 2=L1 prefetch resident, 3=demand cooldown

uint32_t clock_load;
uint32_t role_clock;
uint32_t next_generation;

unsigned stat_index(unsigned role, unsigned target) {
  return (role << 6) | target;
}

unsigned line_hash(uint64_t line) {
  line ^= line >> 17;
  line ^= line >> 9;
  return static_cast<unsigned>(line) & (TRACK_COUNT - 1);
}

int find_role(uint64_t ip, unsigned anchor) {
  for (int i = 0; i < ROLE_COUNT; ++i)
    if (roles[i].valid && roles[i].ip == ip && roles[i].anchor == anchor)
      return i;
  return -1;
}

int get_or_create_role(uint64_t ip, unsigned anchor) {
  int found = find_role(ip, anchor);
  if (found >= 0) return found;

  int victim = 0;
  for (int i = 0; i < ROLE_COUNT; ++i) {
    if (!roles[i].valid) { victim = i; break; }
    if (roles[i].stamp < roles[victim].stamp) victim = i;
  }
  memset(&roles[victim], 0, sizeof(roles[victim]));
  memset(learned[victim], 0, sizeof(learned[victim]));
  memset(useful[victim], 0, sizeof(useful[victim]));
  memset(unused[victim], 0, sizeof(unused[victim]));
  memset(attempts[victim], 0, sizeof(attempts[victim]));
  roles[victim].ip = ip;
  roles[victim].anchor = static_cast<uint8_t>(anchor);
  roles[victim].valid = 1;
  roles[victim].generation = ++next_generation;
  roles[victim].stamp = ++role_clock;
  return victim;
}

void reward_prediction(uint64_t line) {
  const unsigned h = line_hash(line);
  if (tracked_state[h] == 0 || tracked_line[h] != line) return;
  if (tracked_state[h] == 2) {
    const unsigned r = tracked_role[h];
    const unsigned t = tracked_target[h];
    if (r < ROLE_COUNT && roles[r].valid &&
        roles[r].generation == tracked_generation[h] && useful[r][t] < 15)
      ++useful[r][t];
  }
  tracked_state[h] = 3;
  tracked_expiry[h] = clock_load + 64;
}

void penalize_eviction(uint64_t line) {
  const unsigned h = line_hash(line);
  if (tracked_state[h] != 2 || tracked_line[h] != line) return;
  const unsigned r = tracked_role[h];
  const unsigned t = tracked_target[h];
  if (r < ROLE_COUNT && roles[r].valid &&
      roles[r].generation == tracked_generation[h] && unused[r][t] < 15)
    ++unused[r][t];
  tracked_state[h] = 0;
}

void observe_consumer(uint64_t ip, unsigned offset, bool was_useful) {
  const uint64_t bit = uint64_t(1) << offset;
  for (int i = 0; i < ROLE_COUNT; ++i) {
    Role& r = roles[i];
    if (!r.valid || r.ip != ip || r.window == 0) continue;
    r.stamp = ++role_clock;
    r.candidates |= bit;
    if (was_useful && (r.labeled & bit) == 0) {
      r.labeled |= bit;
      uint8_t& n = learned[i][offset];
      if (n < 15) ++n;
    }
    --r.window;
  }

  if (!was_useful) return;
  const int index = get_or_create_role(ip, offset);
  Role& r = roles[index];
  r.stamp = ++role_clock;
  if (r.window == 0) {
    r.candidates = 0;
    r.labeled = 0;
  }
  r.window = OBS_WINDOW;
}

bool already_tracked(uint64_t line) {
  const unsigned h = line_hash(line);
  if (tracked_state[h] == 0 || tracked_line[h] != line) return false;
  if ((tracked_state[h] == 1 || tracked_state[h] == 3) &&
      clock_load > tracked_expiry[h]) {
    tracked_state[h] = 0;
    return false;
  }
  return true;
}
}

void pf_init() {
  memset(roles, 0, sizeof(roles));
  memset(learned, 0, sizeof(learned));
  memset(useful, 0, sizeof(useful));
  memset(unused, 0, sizeof(unused));
  memset(attempts, 0, sizeof(attempts));
  memset(tracked_line, 0, sizeof(tracked_line));
  memset(tracked_generation, 0, sizeof(tracked_generation));
  memset(tracked_expiry, 0, sizeof(tracked_expiry));
  memset(tracked_role, 0, sizeof(tracked_role));
  memset(tracked_target, 0, sizeof(tracked_target));
  memset(tracked_state, 0, sizeof(tracked_state));
  clock_load = 0;
  role_clock = 0;
  next_generation = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)type;
  ++clock_load;
  const uint64_t line = addr >> 6;
  const unsigned offset = static_cast<unsigned>(line & 63u);
  const bool useful_hit = useful_prefetch != 0;

  if (useful_hit) reward_prediction(line);
  observe_consumer(ip, offset, useful_hit);

  // Select one learned companion for this consumer; page-relative targeting
  // keeps requests within the physically contiguous 4 KiB page.
  int best_role = -1;
  unsigned best_target = 0;
  int best_score = -1;
  for (int r = 0; r < ROLE_COUNT; ++r) {
    if (!roles[r].valid || roles[r].ip != ip) continue;
    roles[r].stamp = ++role_clock;
    for (unsigned target = 0; target < 64; ++target) {
      if (target == offset) continue;
      const unsigned idx = stat_index(static_cast<unsigned>(r), target);
      if (learned[r][target] < LEARN_FOR_L2) continue;
      // A history of unused L1 fills can veto a weak association.
      if (unused[r][target] >= useful[r][target] + 3) continue;
      const int score = static_cast<int>(learned[r][target]) * 4 +
                        static_cast<int>(useful[r][target]) * 2 -
                        static_cast<int>(unused[r][target]) * 3;
      (void)idx;
      if (score > best_score) {
        best_score = score;
        best_role = r;
        best_target = target;
      }
    }
  }

  if (best_role < 0) return;
  const uint64_t target_line = (line & ~uint64_t(63)) | best_target;
  if (already_tracked(target_line)) return;

  const bool to_l1 = learned[best_role][best_target] >= LEARN_FOR_L1 &&
                     unused[best_role][best_target] <= useful[best_role][best_target] + 1;
  if (prefetch_line(target_line << 6, to_l1 ? 1 : 0) == 0) return;

  const unsigned h = line_hash(target_line);
  tracked_line[h] = target_line;
  tracked_role[h] = static_cast<uint8_t>(best_role);
  tracked_target[h] = static_cast<uint8_t>(best_target);
  tracked_generation[h] = roles[best_role].generation;
  tracked_state[h] = to_l1 ? 2 : 1;
  tracked_expiry[h] = clock_load + (to_l1 ? 512 : 96);
  uint8_t& n = attempts[best_role][best_target];
  if (n < 15) ++n;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  if (evicted_addr != 0) penalize_eviction(evicted_addr >> 6);

  const unsigned h = line_hash(line);
  if (prefetch) {
    if (tracked_state[h] != 0 && tracked_line[h] == line && tracked_state[h] != 3)
      tracked_state[h] = 2;
  } else if (tracked_state[h] == 1 && tracked_line[h] == line) {
    // A demand fill following an L2-only request is not an L1 useful-prefetch hit.
    tracked_state[h] = 3;
    tracked_expiry[h] = clock_load + 64;
  }
}