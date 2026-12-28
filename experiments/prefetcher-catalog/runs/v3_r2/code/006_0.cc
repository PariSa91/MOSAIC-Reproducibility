#include "pf_api.h"

namespace {
constexpr uint32_t NUM_SETS = 64;
constexpr uint32_t RECORDS_PER_SET = 16;
constexpr uint32_t NUM_RECORDS = NUM_SETS * RECORDS_PER_SET;
constexpr uint32_t IP_ENTRIES = 512;
constexpr uint32_t MAX_LEAD = 36;

// flags: valid, resident, waiting for return, request outstanding,
// prefetched fill still resident and not yet known useful.
struct TimingRecord {
  uint64_t tag_plus_one;
  uint32_t last_evict_fill;
  uint16_t interval;
  uint8_t confidence;
  uint8_t flags;
};
static_assert(sizeof(TimingRecord) == 16, "timing record layout");

struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int32_t stride;
  uint32_t valid;
};

TimingRecord records[NUM_RECORDS];
uint32_t set_fill_count[NUM_SETS];
uint8_t set_lead[NUM_SETS];
uint16_t set_good[NUM_SETS];
uint16_t set_bad[NUM_SETS];
IpEntry ip_table[IP_ENTRIES];
uint32_t scan_cursor;
uint32_t refusal_streak;
uint32_t refusal_cooldown;

uint64_t mix(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

uint32_t record_index(uint64_t line) {
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  return set * RECORDS_PER_SET +
         (static_cast<uint32_t>(mix(line >> 6)) & (RECORDS_PER_SET - 1));
}

TimingRecord *find_record(uint64_t line) {
  TimingRecord &r = records[record_index(line)];
  if ((r.flags & 1) && r.tag_plus_one == line + 1) return &r;
  return nullptr;
}

TimingRecord &get_record(uint64_t line) {
  TimingRecord &r = records[record_index(line)];
  if (!(r.flags & 1) || r.tag_plus_one != line + 1) {
    memset(&r, 0, sizeof(r));
    r.tag_plus_one = line + 1;
    r.flags = 1;
  }
  return r;
}

void age_set_quality(uint32_t set) {
  set_good[set] = static_cast<uint16_t>(set_good[set] >> 1);
  set_bad[set] = static_cast<uint16_t>(set_bad[set] >> 1);
}

void note_late(uint32_t set) {
  const uint32_t next = static_cast<uint32_t>(set_lead[set]) + 3;
  set_lead[set] = static_cast<uint8_t>(next > MAX_LEAD ? MAX_LEAD : next);
}

void note_useful(uint32_t set) {
  if (set_good[set] == 65535) age_set_quality(set);
  ++set_good[set];
  if (set_lead[set] > 2) --set_lead[set];
}

void note_unused(uint32_t set) {
  if (set_bad[set] == 65535) age_set_quality(set);
  ++set_bad[set];
}

void train_return(TimingRecord &r, uint32_t set) {
  const uint32_t elapsed = set_fill_count[set] - r.last_evict_fill;
  const uint32_t observed = std::max<uint32_t>(1, std::min<uint32_t>(65535, elapsed));
  if (r.interval == 0) {
    r.interval = static_cast<uint16_t>(observed);
    r.confidence = 1;
  } else {
    const uint32_t old = r.interval;
    const uint32_t diff = observed > old ? observed - old : old - observed;
    const uint32_t tolerance = std::max<uint32_t>(2, old / 3);
    if (diff <= tolerance) {
      if (r.confidence < 3) ++r.confidence;
      r.interval = static_cast<uint16_t>((3 * old + observed + 2) / 4);
    } else {
      if (r.confidence > 0) --r.confidence;
      r.interval = static_cast<uint16_t>((old + 3 * observed + 2) / 4);
    }
  }
  r.flags &= static_cast<uint8_t>(~4);
}

struct Candidate {
  TimingRecord *record;
  uint64_t line;
  uint32_t remaining;
  uint32_t set;
};

bool best_in_set(uint32_t set, Candidate &best) {
  bool found = false;
  const uint32_t base = set * RECORDS_PER_SET;
  for (uint32_t i = 0; i < RECORDS_PER_SET; ++i) {
    TimingRecord &r = records[base + i];
    if (!(r.flags & 1) || !(r.flags & 4) || (r.flags & 2) || (r.flags & 8) ||
        r.interval == 0 || r.confidence < 2)
      continue;

    const uint64_t line = r.tag_plus_one - 1;
    const uint32_t line_set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
    // In sets with a sustained record of unused fills, demand a fully trained
    // return interval before allowing it to consume a prefetch request.
    if (set_bad[line_set] >= 12 &&
        static_cast<uint32_t>(set_bad[line_set]) >
            2u * static_cast<uint32_t>(set_good[line_set]) &&
        r.confidence < 3)
      continue;

    const uint32_t elapsed = set_fill_count[line_set] - r.last_evict_fill;
    const uint32_t interval = r.interval;
    const uint32_t lead = set_lead[line_set];
    if (elapsed >= interval || elapsed + lead < interval) continue;

    const uint32_t remaining = interval - elapsed;
    if (!found || remaining < best.remaining) {
      best.record = &r;
      best.line = line;
      best.remaining = remaining;
      best.set = line_set;
      found = true;
    }
  }
  return found;
}

bool find_candidate(uint32_t accessed_set, Candidate &best) {
  bool found = best_in_set(accessed_set, best);
  for (int i = 0; i < 4; ++i) {
    const uint32_t set = scan_cursor++ & (NUM_SETS - 1);
    if (set == accessed_set) continue;
    Candidate candidate;
    if (best_in_set(set, candidate) &&
        (!found || candidate.remaining < best.remaining)) {
      best = candidate;
      found = true;
    }
  }
  return found;
}

bool request_prefetch(uint64_t line) {
  if (refusal_cooldown != 0) return false;
  if (prefetch_line(line << 6, 1) != 0) {
    if (refusal_streak > 0) --refusal_streak;
    return true;
  }
  if (refusal_streak < 8) ++refusal_streak;
  const uint32_t shift = std::min<uint32_t>(refusal_streak, 4);
  refusal_cooldown = 1u << shift;
  return false;
}

bool update_ip_stride(uint64_t line, uint64_t ip, int32_t &predicted_stride) {
  IpEntry &e = ip_table[static_cast<uint32_t>(mix(ip)) & (IP_ENTRIES - 1)];
  predicted_stride = 0;
  if (!e.valid || e.tag != ip) {
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.valid = 1;
    return false;
  }

  const int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  bool ready = false;
  if (delta != 0 && delta >= -32768 && delta <= 32768) {
    if (delta == e.stride) {
      predicted_stride = static_cast<int32_t>(delta);
      ready = true;
    }
    e.stride = static_cast<int32_t>(delta);
  }
  e.last_line = line;
  return ready;
}

void issue_stride(uint64_t line, int32_t stride) {
  for (int d = 1; d <= 3; ++d) {
    const int64_t candidate = static_cast<int64_t>(line) +
                              static_cast<int64_t>(stride) * d;
    if (candidate < 0) break;
    const uint64_t pf_line = static_cast<uint64_t>(candidate);
    if ((pf_line >> 6) != (line >> 6)) break;
    if (request_prefetch(pf_line)) continue;
    break;
  }
}
} // namespace

void pf_init() {
  memset(records, 0, sizeof(records));
  memset(set_fill_count, 0, sizeof(set_fill_count));
  memset(set_good, 0, sizeof(set_good));
  memset(set_bad, 0, sizeof(set_bad));
  memset(ip_table, 0, sizeof(ip_table));
  for (uint32_t i = 0; i < NUM_SETS; ++i) set_lead[i] = 8;
  scan_cursor = 0;
  refusal_streak = 0;
  refusal_cooldown = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  if (refusal_cooldown != 0) --refusal_cooldown;

  const uint64_t line = addr >> 6;
  const uint32_t set = static_cast<uint32_t>(line) & (NUM_SETS - 1);
  TimingRecord *r = find_record(line);

  if (r != nullptr) {
    if (r->flags & 4) train_return(*r, set);
    if (r->flags & 8) note_late(set);
    if (useful_prefetch) {
      note_useful(set);
      r->flags &= static_cast<uint8_t>(~16);
    }
    if (cache_hit) r->flags |= 2;
  }

  int32_t stride = 0;
  const bool stride_ready = update_ip_stride(line, ip, stride);

  Candidate candidate;
  if (find_candidate(set, candidate)) {
    if (request_prefetch(candidate.line)) candidate.record->flags |= 8;
    return;
  }

  // Stride remains a fallback only when no return-timing candidate is ready.
  if (stride_ready) issue_stride(line, stride);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)way;
  if (set < 0 || set >= static_cast<int>(NUM_SETS)) return;

  const uint32_t fill_set = static_cast<uint32_t>(set);
  ++set_fill_count[fill_set];

  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    TimingRecord &old = get_record(evicted_line);
    const uint32_t old_set = static_cast<uint32_t>(evicted_line) & (NUM_SETS - 1);
    if (old.flags & 16) {
      note_unused(old_set);
      if (old.confidence > 0) --old.confidence;
      old.flags &= static_cast<uint8_t>(~16);
    }
    old.last_evict_fill = set_fill_count[fill_set];
    old.flags = static_cast<uint8_t>((old.flags | 4) & ~2);
    old.flags &= static_cast<uint8_t>(~8);
  }

  const uint64_t line = addr >> 6;
  TimingRecord &incoming = get_record(line);
  incoming.flags |= 2;
  incoming.flags &= static_cast<uint8_t>(~(4 | 8 | 16));
  if (prefetch) incoming.flags |= 16;
}