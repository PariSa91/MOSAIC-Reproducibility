#include "pf_api.h"

namespace {
constexpr int NUM_SETS = 64;
constexpr int NUM_WAYS = 12;
constexpr int RECORDS_PER_SET = 8;
constexpr uint64_t RECORD_LIFETIME = 8192;
constexpr uint8_t PREFETCH_CONFIDENCE = 2;

struct Record {
  uint64_t line;
  uint64_t last_event;
  uint8_t signature;
  uint8_t confidence;
  bool valid;
  bool awaiting_return;
  bool in_flight;
};

struct ResidentWay {
  uint64_t line;
  uint64_t last_use;
  bool valid;
};

Record records[NUM_SETS][RECORDS_PER_SET];
ResidentWay ways[NUM_SETS][NUM_WAYS];
uint8_t set_signature[NUM_SETS];
uint64_t event_count;
uint64_t queued_line[NUM_SETS];
bool queued[NUM_SETS];
int queue_cursor;

int set_for_line(uint64_t line) {
  return static_cast<int>(line % NUM_SETS);
}

int find_way(int set, uint64_t line) {
  for (int w = 0; w < NUM_WAYS; ++w)
    if (ways[set][w].valid && ways[set][w].line == line)
      return w;
  return -1;
}

bool is_resident(int set, uint64_t line) {
  return find_way(set, line) >= 0;
}

void touch_way(int set, int way) {
  ways[set][way].last_use = ++event_count;
}

int incoming_rank(int set, int way) {
  if (!ways[set][way].valid)
    return 15;
  int rank = 0;
  for (int w = 0; w < NUM_WAYS; ++w)
    if (w != way && ways[set][w].valid &&
        ways[set][w].last_use > ways[set][way].last_use)
      ++rank;
  return rank;
}

uint8_t advance_signature(uint8_t signature, int rank) {
  const uint8_t rotated = static_cast<uint8_t>((signature << 3) | (signature >> 5));
  const uint8_t rank_code = static_cast<uint8_t>((rank * 29 + 0x53) & 0xff);
  return static_cast<uint8_t>(rotated ^ rank_code);
}

int bit_distance(uint8_t a, uint8_t b) {
  uint8_t x = static_cast<uint8_t>(a ^ b);
  int count = 0;
  for (int i = 0; i < 8; ++i) {
    count += x & 1;
    x >>= 1;
  }
  return count;
}

int find_record(int set, uint64_t line, uint8_t signature) {
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (r.valid && r.line == line && r.signature == signature)
      return i;
  }
  return -1;
}

int allocate_record(int set) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (!records[set][i].valid)
      return i;

  int victim = -1;
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!r.in_flight && (victim < 0 || r.last_event < records[set][victim].last_event))
      victim = i;
  }
  if (victim >= 0)
    return victim;
  return 0;
}

void record_eviction(int set, uint64_t line, uint8_t signature) {
  int i = find_record(set, line, signature);
  if (i < 0) {
    i = allocate_record(set);
    records[set][i] = Record{};
    records[set][i].valid = true;
    records[set][i].line = line;
    records[set][i].signature = signature;
  }
  Record &r = records[set][i];
  r.last_event = event_count;
  r.awaiting_return = true;
}

void learn_return_on_miss(int set, uint64_t line) {
  int best = -1;
  int best_distance = 3;
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    Record &r = records[set][i];
    if (!r.valid || r.line != line || !r.awaiting_return)
      continue;
    if (event_count - r.last_event > RECORD_LIFETIME) {
      r.valid = false;
      continue;
    }
    const int distance = bit_distance(r.signature, set_signature[set]);
    if (distance <= 2 && distance < best_distance) {
      best = i;
      best_distance = distance;
    }
  }
  if (best >= 0) {
    Record &r = records[set][best];
    if (r.confidence < 7)
      ++r.confidence;
    r.awaiting_return = false;
    r.last_event = event_count;
  }
}

void queue_prediction(int set, uint8_t signature) {
  int best = -1;
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    const Record &r = records[set][i];
    if (!r.valid || r.signature != signature ||
        r.confidence < PREFETCH_CONFIDENCE || r.in_flight ||
        event_count - r.last_event > RECORD_LIFETIME || is_resident(set, r.line))
      continue;
    if (best < 0 || r.confidence > records[set][best].confidence)
      best = i;
  }
  if (best >= 0) {
    queued_line[set] = records[set][best].line;
    queued[set] = true;
  }
}

void service_one_queued(uint64_t current_line) {
  for (int n = 0; n < NUM_SETS; ++n) {
    const int set = (queue_cursor + n) % NUM_SETS;
    if (!queued[set])
      continue;
    const uint64_t line = queued_line[set];
    if (line == current_line || is_resident(set, line)) {
      queued[set] = false;
      queue_cursor = (set + 1) % NUM_SETS;
      return;
    }

    bool already_in_flight = false;
    for (int i = 0; i < RECORDS_PER_SET; ++i) {
      Record &r = records[set][i];
      if (r.valid && r.line == line && r.in_flight)
        already_in_flight = true;
    }
    if (already_in_flight) {
      queued[set] = false;
      queue_cursor = (set + 1) % NUM_SETS;
      return;
    }

    if (prefetch_line(line << 6, 1)) {
      for (int i = 0; i < RECORDS_PER_SET; ++i) {
        Record &r = records[set][i];
        if (r.valid && r.line == line)
          r.in_flight = true;
      }
      queued[set] = false;
    }
    queue_cursor = (set + 1) % NUM_SETS;
    return;
  }
}
}

void pf_init() {
  std::memset(records, 0, sizeof(records));
  std::memset(ways, 0, sizeof(ways));
  std::memset(set_signature, 0, sizeof(set_signature));
  std::memset(queued_line, 0, sizeof(queued_line));
  std::memset(queued, 0, sizeof(queued));
  event_count = 0;
  queue_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)ip;
  (void)useful_prefetch;
  (void)type;
  const uint64_t line = addr >> 6;
  const int set = set_for_line(line);
  ++event_count;

  if (!cache_hit)
    learn_return_on_miss(set, line);
  else {
    const int way = find_way(set, line);
    if (way >= 0)
      touch_way(set, way);
  }

  service_one_queued(line);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)prefetch;
  if (set < 0 || set >= NUM_SETS || way < 0 || way >= NUM_WAYS)
    return;

  const uint64_t line = addr >> 6;
  const int rank = incoming_rank(set, way);
  set_signature[set] = advance_signature(set_signature[set], rank);
  const uint8_t signature = set_signature[set];

  if (evicted_addr != 0) {
    queue_prediction(set, signature);
    record_eviction(set, evicted_addr >> 6, signature);
  }

  // The fill replaces the prior contents of this way, if any.
  ways[set][way].valid = false;
  if (evicted_addr != 0) {
    const uint64_t victim_line = evicted_addr >> 6;
    for (int i = 0; i < RECORDS_PER_SET; ++i) {
      Record &r = records[set][i];
      if (r.valid && r.line == victim_line)
        r.in_flight = false;
    }
  }

  ways[set][way].line = line;
  ways[set][way].valid = true;
  ways[set][way].last_use = ++event_count;

  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    Record &r = records[set][i];
    if (r.valid && r.line == line)
      r.in_flight = false;
  }
}