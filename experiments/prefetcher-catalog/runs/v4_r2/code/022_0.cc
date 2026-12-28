#include "pf_api.h"

namespace {
constexpr int TRIGGER_ENTRIES = 1024;
constexpr int TARGETS_PER_TRIGGER = 4;
constexpr int HISTORY_SIZE = 24;
constexpr int STRIDE_ENTRIES = 512;
constexpr int RECENT_SIZE = 256;

// A behavioral threshold: halving or doubling it changes the support needed
// before a learned target is considered.
static const int MIN_SUPPORT = 2;

struct Target {
  uint8_t offset;
  uint8_t support;
  uint8_t lag_sum;
  uint8_t lag_count;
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
struct StrideEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t confidence;
  bool valid;
};
struct RecentEntry {
  uint64_t line;
  uint64_t event;
  bool valid;
};

TriggerEntry triggers[TRIGGER_ENTRIES];
HistoryEntry history[HISTORY_SIZE];
StrideEntry strides[STRIDE_ENTRIES];
RecentEntry recent[RECENT_SIZE];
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

uint32_t pc_hash(uint64_t ip) {
  return mix32(static_cast<uint32_t>(ip) ^ static_cast<uint32_t>(ip >> 32));
}

uint16_t make_key(uint64_t ip, uint8_t offset) {
  uint16_t pc_class = static_cast<uint16_t>(pc_hash(ip) & 1023U);
  return static_cast<uint16_t>((pc_class << 6) | offset);
}

TriggerEntry &lookup_trigger(uint16_t key) {
  unsigned index = mix32(static_cast<uint32_t>(key) * 0x9e3779b9U) % TRIGGER_ENTRIES;
  TriggerEntry &e = triggers[index];
  if (!e.valid || e.key != key) {
    e.valid = true;
    e.key = key;
    for (int i = 0; i < TARGETS_PER_TRIGGER; ++i) {
      e.targets[i].offset = 255;
      e.targets[i].support = 0;
      e.targets[i].lag_sum = 0;
      e.targets[i].lag_count = 0;
    }
  }
  return e;
}

void learn_target(uint16_t key, uint8_t offset, unsigned lag) {
  TriggerEntry &e = lookup_trigger(key);
  int empty = -1;
  int weakest = 0;
  for (int i = 0; i < TARGETS_PER_TRIGGER; ++i) {
    Target &t = e.targets[i];
    if (t.offset == offset) {
      if (t.support < 15) ++t.support;
      if (t.lag_count < 15) {
        ++t.lag_count;
        unsigned sum = static_cast<unsigned>(t.lag_sum) + (lag > 15 ? 15 : lag);
        t.lag_sum = static_cast<uint8_t>(sum > 255 ? 255 : sum);
      }
      return;
    }
    if (t.offset == 255 && empty < 0) empty = i;
    if (t.support < e.targets[weakest].support) weakest = i;
  }
  int slot = empty >= 0 ? empty : weakest;
  if (empty >= 0 || e.targets[slot].support <= 1) {
    Target &t = e.targets[slot];
    t.offset = offset;
    t.support = 1;
    t.lag_sum = static_cast<uint8_t>(lag > 15 ? 15 : lag);
    t.lag_count = 1;
  } else {
    --e.targets[slot].support;
  }
}

bool requested_recently(uint64_t line) {
  for (int i = 0; i < RECENT_SIZE; ++i) {
    if (recent[i].valid && recent[i].line == line &&
        event_number - recent[i].event <= 96) return true;
  }
  return false;
}

void remember_request(uint64_t line) {
  RecentEntry &r = recent[recent_cursor++ % RECENT_SIZE];
  r.line = line;
  r.event = event_number;
  r.valid = true;
}

int update_stride(uint64_t ip, uint64_t line, int64_t &predicted_stride) {
  unsigned index = pc_hash(ip) % STRIDE_ENTRIES;
  StrideEntry &e = strides[index];
  if (!e.valid || e.tag != ip) {
    e.valid = true;
    e.tag = ip;
    e.last_line = line;
    e.stride = 0;
    e.confidence = 0;
    predicted_stride = 0;
    return 0;
  }
  int64_t delta = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (delta != 0 && delta == e.stride) {
    if (e.confidence < 3) ++e.confidence;
  } else if (delta != 0) {
    e.stride = delta;
    e.confidence = 0;
  }
  e.last_line = line;
  predicted_stride = e.stride;
  return e.confidence;
}

void decay_support() {
  for (int i = 0; i < TRIGGER_ENTRIES; ++i) {
    if (!triggers[i].valid) continue;
    for (int j = 0; j < TARGETS_PER_TRIGGER; ++j) {
      Target &t = triggers[i].targets[j];
      t.support = static_cast<uint8_t>(t.support >> 1);
      if (t.support == 0) {
        t.offset = 255;
        t.lag_sum = 0;
        t.lag_count = 0;
      }
    }
  }
}
}

void pf_init() {
  memset(triggers, 0, sizeof(triggers));
  memset(history, 0, sizeof(history));
  memset(strides, 0, sizeof(strides));
  memset(recent, 0, sizeof(recent));
  event_number = 0;
  history_cursor = 0;
  recent_cursor = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)cache_hit;
  (void)useful_prefetch;
  (void)type;
  ++event_number;
  if ((event_number & 16383U) == 0) decay_support();

  uint64_t line = addr >> 6;
  uint64_t page = line >> 6;
  uint8_t offset = static_cast<uint8_t>(line & 63U);
  uint16_t key = make_key(ip, offset);

  // Learn ordered same-page transitions from the bounded access history.
  for (int i = 0; i < HISTORY_SIZE; ++i) {
    const HistoryEntry &h = history[i];
    if (h.valid && h.page == page && h.offset != offset) {
      uint64_t age = event_number - h.event;
      if (age <= HISTORY_SIZE) learn_target(h.key, offset, static_cast<unsigned>(age));
    }
  }

  int64_t predicted_stride = 0;
  int stride_confidence = update_stride(ip, line, predicted_stride);
  TriggerEntry &e = lookup_trigger(key);

  // Rank by the learned transition evidence. Stride agreement and the observed
  // transition lag modify the same score rather than selecting a separate mode.
  bool tried[TARGETS_PER_TRIGGER] = {};
  int issued = 0;
  for (int attempt = 0; attempt < TARGETS_PER_TRIGGER && issued < 2; ++attempt) {
    int best = -1;
    int best_score = -1;
    for (int i = 0; i < TARGETS_PER_TRIGGER; ++i) {
      const Target &t = e.targets[i];
      if (tried[i] || t.offset >= 64 || t.offset == offset || t.support < MIN_SUPPORT) continue;
      uint64_t target_line = (page << 6) | t.offset;
      int score = static_cast<int>(t.support) * 4;
      bool stride_match = stride_confidence >= 1 && predicted_stride != 0 &&
                          static_cast<uint64_t>(static_cast<int64_t>(line) + predicted_stride) == target_line;
      if (stride_match) score += 6 + stride_confidence;
      unsigned mean_lag = t.lag_count ? (t.lag_sum / t.lag_count) : 0;
      // A repeated, non-immediate transition has more opportunity to arrive on time.
      if (mean_lag >= 3 && mean_lag <= 15) score += 2;
      if (score > best_score) {
        best_score = score;
        best = i;
      }
    }
    if (best < 0) break;
    tried[best] = true;
    const Target &t = e.targets[best];
    uint64_t target_line = (page << 6) | t.offset;
    if (requested_recently(target_line)) continue;

    bool stride_match = stride_confidence >= 1 && predicted_stride != 0 &&
                        static_cast<uint64_t>(static_cast<int64_t>(line) + predicted_stride) == target_line;
    int fill_l1 = (stride_match || t.support >= 3) ? 1 : 0;
    if (!prefetch_line(target_line << 6, fill_l1)) continue;
    remember_request(target_line);
    ++issued;
  }

  HistoryEntry &h = history[history_cursor++ % HISTORY_SIZE];
  h.page = page;
  h.event = event_number;
  h.key = key;
  h.offset = offset;
  h.valid = true;
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)addr;
  (void)set;
  (void)way;
  (void)prefetch;
  (void)evicted_addr;
}