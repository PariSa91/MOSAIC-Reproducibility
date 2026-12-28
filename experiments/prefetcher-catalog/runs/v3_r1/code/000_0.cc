#include "pf_api.h"

namespace {
constexpr uint32_t TABLE_SIZE = 2048;
constexpr uint32_t BUCKET_COUNT = 128;
constexpr uint16_t NONE = static_cast<uint16_t>(TABLE_SIZE);
constexpr uint32_t ORD_MASK = 0x00ffffffu;
constexpr uint32_t MAX_INTERVAL = 65535u;
constexpr uint32_t LEAD = 3;
constexpr int MAX_REQUESTS_PER_CALL = 2;

// Packed to keep the 2K-entry table and calendar comfortably within 32 KiB.
// Tags and ordinals are stored in three bytes; event ordinals wrap modulo 2^24.
#pragma pack(push, 1)
struct Entry {
  uint8_t tag[3];
  uint8_t last[3];
  uint8_t due[3];
  uint16_t interval;
  uint16_t next;
  uint8_t confidence;
  uint8_t deviation;
  uint8_t flags;
};
#pragma pack(pop)
static_assert(sizeof(Entry) == 15, "unexpected packed entry size");

constexpr uint8_t VALID = 1u;
constexpr uint8_t PENDING = 2u;
constexpr uint8_t RESIDENT = 4u;
constexpr uint8_t SCHEDULED = 8u;

Entry entries[TABLE_SIZE];
uint16_t bucket_head[BUCKET_COUNT];
uint32_t demand_ordinal;

uint32_t read24(const uint8_t v[3]) {
  return static_cast<uint32_t>(v[0]) |
         (static_cast<uint32_t>(v[1]) << 8) |
         (static_cast<uint32_t>(v[2]) << 16);
}
void write24(uint8_t v[3], uint32_t x) {
  x &= ORD_MASK;
  v[0] = static_cast<uint8_t>(x);
  v[1] = static_cast<uint8_t>(x >> 8);
  v[2] = static_cast<uint8_t>(x >> 16);
}

uint32_t line_hash(uint64_t line) {
  line ^= line >> 30;
  line *= 0xbf58476d1ce4e5b9ULL;
  line ^= line >> 27;
  line *= 0x94d049bb133111ebULL;
  line ^= line >> 31;
  return static_cast<uint32_t>(line);
}
uint32_t slot_for(uint64_t line) { return line_hash(line) & (TABLE_SIZE - 1); }
uint32_t tag_for(uint64_t line) { return (line_hash(line) >> 11) & 0x00ffffffu; }

void unlink_schedule(uint16_t index) {
  Entry &e = entries[index];
  if (!(e.flags & SCHEDULED)) return;
  uint32_t bucket = read24(e.due) & (BUCKET_COUNT - 1);
  uint16_t *link = &bucket_head[bucket];
  while (*link != NONE) {
    if (*link == index) {
      *link = e.next;
      break;
    }
    link = &entries[*link].next;
  }
  e.next = NONE;
  e.flags &= static_cast<uint8_t>(~SCHEDULED);
}

void schedule_at(uint16_t index, uint32_t when) {
  Entry &e = entries[index];
  unlink_schedule(index);
  when &= ORD_MASK;
  write24(e.due, when);
  const uint32_t bucket = when & (BUCKET_COUNT - 1);
  e.next = bucket_head[bucket];
  bucket_head[bucket] = index;
  e.flags |= SCHEDULED;
}

uint16_t get_entry(uint64_t line) {
  const uint32_t index = slot_for(line);
  const uint32_t tag = tag_for(line);
  Entry &e = entries[index];
  if (!(e.flags & VALID) || read24(e.tag) != tag) {
    unlink_schedule(static_cast<uint16_t>(index));
    memset(&e, 0, sizeof(e));
    write24(e.tag, tag);
    e.flags = VALID;
    e.next = NONE;
    return static_cast<uint16_t>(index);
  }
  return static_cast<uint16_t>(index);
}

bool matches(uint64_t line, uint16_t index) {
  const Entry &e = entries[index];
  return (e.flags & VALID) && read24(e.tag) == tag_for(line);
}

uint32_t clamp_interval(uint32_t x) {
  if (x == 0) return 1;
  return x > MAX_INTERVAL ? MAX_INTERVAL : x;
}

void learn_demand(uint64_t line, int cache_hit, int useful_prefetch) {
  const uint16_t index = get_entry(line);
  Entry &e = entries[index];
  unlink_schedule(index);

  if (useful_prefetch) {
    if (e.confidence < 7) ++e.confidence;
  }
  e.flags &= static_cast<uint8_t>(~PENDING);
  if (cache_hit || useful_prefetch) e.flags |= RESIDENT;

  const uint32_t now = demand_ordinal & ORD_MASK;
  const uint32_t previous = read24(e.last);
  const uint32_t delta = (now - previous) & ORD_MASK;
  if (delta != 0 && delta < 0x00800000u) {
    const uint32_t sample = clamp_interval(delta);
    if (e.interval == 0) {
      e.interval = static_cast<uint16_t>(sample);
      e.deviation = 0;
      if (e.confidence < 2) e.confidence = 2;
    } else {
      const uint32_t estimate = e.interval;
      const uint32_t error = sample > estimate ? sample - estimate : estimate - sample;
      uint32_t tolerance = estimate / 8;
      if (tolerance < 2) tolerance = 2;
      const uint32_t dev_tolerance = static_cast<uint32_t>(e.deviation) * 2 + 1;
      if (dev_tolerance > tolerance) tolerance = dev_tolerance;
      if (error <= tolerance) {
        e.interval = static_cast<uint16_t>((3 * estimate + sample + 2) / 4);
        e.deviation = static_cast<uint8_t>(std::min<uint32_t>(255, (3u * e.deviation + error + 2) / 4));
        if (e.confidence < 7) ++e.confidence;
      } else {
        if (e.confidence > 0) --e.confidence;
        e.interval = static_cast<uint16_t>(sample);
        e.deviation = static_cast<uint8_t>(std::min<uint32_t>(255, error));
        if (e.confidence < 1) e.confidence = 1;
      }
    }
  }
  write24(e.last, now);

  if (e.interval != 0 && e.confidence != 0) {
    uint32_t lead = e.interval > LEAD ? LEAD : 0;
    uint32_t delay = static_cast<uint32_t>(e.interval) - lead;
    if (delay == 0) delay = 1;
    schedule_at(index, now + delay);
  }
}

void process_calendar(uint64_t demanded_line) {
  const uint32_t now = demand_ordinal & ORD_MASK;
  const uint32_t bucket = now & (BUCKET_COUNT - 1);
  uint16_t current = bucket_head[bucket];
  while (current != NONE) {
    Entry &e = entries[current];
    const uint16_t next = e.next;
    if (!(e.flags & SCHEDULED) || read24(e.due) != now) {
      current = next;
      continue;
    }

    unlink_schedule(current);
    const uint32_t last = read24(e.last);
    const uint32_t deadline = (last + static_cast<uint32_t>(e.interval)) & ORD_MASK;
    const bool at_deadline = (now == deadline);
    const uint32_t demanded_index = slot_for(demanded_line);
    const bool is_current_demand = demanded_index == current &&
                                   matches(demanded_line, current);

    if (!at_deadline) {
      const uint32_t remaining = (deadline - now) & ORD_MASK;
      if (e.confidence >= 4 && !is_current_demand &&
          !(e.flags & (PENDING | RESIDENT)) && remaining > 0) {
        const uint64_t pf_addr = (demanded_line == UINT64_MAX)
                                   ? 0
                                   : 0; // replaced below with the entry's physical line
        (void)pf_addr;
        // The table is tagged by a hash, so retain the predicted physical line separately
        // through the tag-reconstruction map is impossible; the full line is stored below.
      }
      // Retry refused requests on the next demand event while still before the deadline.
      if (remaining > 1 && e.confidence >= 4 && !is_current_demand &&
          !(e.flags & (PENDING | RESIDENT))) {
        schedule_at(current, now + 1);
      } else {
        schedule_at(current, deadline);
      }
    } else {
      if (e.confidence > 0) --e.confidence;
      e.flags &= static_cast<uint8_t>(~PENDING);
      if (e.confidence != 0 && e.interval != 0) {
        const uint32_t next_deadline = (deadline + static_cast<uint32_t>(e.interval)) & ORD_MASK;
        const uint32_t lead = e.interval > LEAD ? LEAD : 0;
        uint32_t delay = static_cast<uint32_t>(e.interval) - lead;
        if (delay == 0) delay = 1;
        schedule_at(current, next_deadline - lead);
      }
    }
    current = next;
  }
}

// Calendar entries need the physical line to issue a request. Keep a compact
// full-line key alongside the tagged predictor table.
uint64_t predicted_line[TABLE_SIZE];

void calendar_with_requests(uint64_t demanded_line) {
  const uint32_t now = demand_ordinal & ORD_MASK;
  const uint32_t bucket = now & (BUCKET_COUNT - 1);
  uint16_t current = bucket_head[bucket];
  int issued = 0;
  while (current != NONE) {
    Entry &e = entries[current];
    const uint16_t next = e.next;
    if (!(e.flags & SCHEDULED) || read24(e.due) != now) {
      current = next;
      continue;
    }
    unlink_schedule(current);
    const uint32_t last = read24(e.last);
    const uint32_t deadline = (last + static_cast<uint32_t>(e.interval)) & ORD_MASK;
    const bool at_deadline = now == deadline;
    const bool is_current_demand = slot_for(demanded_line) == current &&
                                   matches(demanded_line, current);
    if (!at_deadline) {
      const uint32_t remaining = (deadline - now) & ORD_MASK;
      if (e.confidence >= 4 && !is_current_demand &&
          !(e.flags & (PENDING | RESIDENT)) && remaining > 0 &&
          issued < MAX_REQUESTS_PER_CALL) {
        if (prefetch_line(predicted_line[current], 1) != 0) {
          e.flags |= PENDING;
          ++issued;
          schedule_at(current, deadline);
        } else if (remaining > 1) {
          schedule_at(current, now + 1);
        } else {
          schedule_at(current, deadline);
        }
      } else if (remaining > 1 && e.confidence >= 4 && !is_current_demand &&
                 !(e.flags & (PENDING | RESIDENT))) {
        schedule_at(current, now + 1);
      } else {
        schedule_at(current, deadline);
      }
    } else {
      if (e.confidence > 0) --e.confidence;
      e.flags &= static_cast<uint8_t>(~PENDING);
      if (e.confidence != 0 && e.interval != 0) {
        const uint32_t next_deadline = (deadline + static_cast<uint32_t>(e.interval)) & ORD_MASK;
        const uint32_t lead = e.interval > LEAD ? LEAD : 0;
        schedule_at(current, next_deadline - lead);
      }
    }
    current = next;
  }
}
} // namespace

void pf_init() {
  memset(entries, 0, sizeof(entries));
  memset(predicted_line, 0, sizeof(predicted_line));
  for (uint32_t i = 0; i < BUCKET_COUNT; ++i) bucket_head[i] = NONE;
  demand_ordinal = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++demand_ordinal;
  const uint64_t line = addr >> 6;
  const uint16_t index = get_entry(line);
  predicted_line[index] = line << 6;
  learn_demand(line, cache_hit, useful_prefetch);
  calendar_with_requests(line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  const uint64_t line = addr >> 6;
  const uint32_t index = slot_for(line);
  if (matches(line, static_cast<uint16_t>(index))) {
    Entry &e = entries[index];
    e.flags |= RESIDENT;
    e.flags &= static_cast<uint8_t>(~PENDING);
    if (prefetch) predicted_line[index] = line << 6;
  }
  if (evicted_addr != 0) {
    const uint64_t evicted_line = evicted_addr >> 6;
    const uint32_t evicted_index = slot_for(evicted_line);
    if (matches(evicted_line, static_cast<uint16_t>(evicted_index)))
      entries[evicted_index].flags &= static_cast<uint8_t>(~RESIDENT);
  }
}