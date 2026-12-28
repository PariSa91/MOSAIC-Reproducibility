#include "pf_api.h"

namespace {
static const int REUSE_THRESHOLD = 1;
static const int RECORDS_PER_SET = 8;
static const int RESIDENTS_PER_SET = 16;
static const int TOKEN_COUNT = 128;

struct Displaced {
  uint64_t line;
  uint64_t last_seen;
  unsigned char reuse;
  unsigned char unused_prefetch_evictions;
  bool witnessed;
  bool valid;
};

struct WayInfo {
  uint64_t line;
  bool prefetched;
  bool used;
  bool valid;
};

struct Resident {
  uint64_t line;
  uint64_t stamp;
  bool valid;
};

struct Token {
  uint64_t line;
  uint64_t expires;
  bool valid;
};

Displaced displaced[64][RECORDS_PER_SET];
WayInfo ways[64][12];
Resident residents[64][RESIDENTS_PER_SET];
Token outstanding[TOKEN_COUNT];
Token pending_demand[TOKEN_COUNT];
unsigned char unused_eviction_pressure[64];
uint64_t clock_tick;

int find_displaced(int set, uint64_t line) {
  for (int i = 0; i < RECORDS_PER_SET; ++i)
    if (displaced[set][i].valid && displaced[set][i].line == line) return i;
  return -1;
}

void record_eviction(int set, uint64_t line, bool unused_prefetch, bool useful_prefetch) {
  int slot = find_displaced(set, line);
  if (slot < 0) {
    slot = 0;
    for (int i = 0; i < RECORDS_PER_SET; ++i) {
      if (!displaced[set][i].valid) { slot = i; break; }
      if (displaced[set][i].last_seen < displaced[set][slot].last_seen) slot = i;
    }
    displaced[set][slot] = {};
    displaced[set][slot].line = line;
    displaced[set][slot].valid = true;
  }
  Displaced &r = displaced[set][slot];
  r.last_seen = clock_tick;
  r.witnessed = false;
  if (unused_prefetch) {
    if (r.unused_prefetch_evictions < 7) ++r.unused_prefetch_evictions;
    if (unused_eviction_pressure[set] < 15) ++unused_eviction_pressure[set];
  }
  if (useful_prefetch && r.reuse < 7) {
    ++r.reuse;
    r.witnessed = true;
  }
}

void note_demand(int set, uint64_t line) {
  int slot = find_displaced(set, line);
  if (slot < 0) return;
  Displaced &r = displaced[set][slot];
  r.last_seen = clock_tick;
  if (!r.witnessed && r.reuse < 7) ++r.reuse;
  r.witnessed = true;
}

void remove_resident(int set, uint64_t line) {
  for (int i = 0; i < RESIDENTS_PER_SET; ++i)
    if (residents[set][i].valid && residents[set][i].line == line)
      residents[set][i].valid = false;
}

void add_resident(int set, uint64_t line) {
  int slot = -1;
  for (int i = 0; i < RESIDENTS_PER_SET; ++i) {
    if (residents[set][i].valid && residents[set][i].line == line) {
      slot = i;
      break;
    }
    if (!residents[set][i].valid && slot < 0) slot = i;
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < RESIDENTS_PER_SET; ++i)
      if (residents[set][i].stamp < residents[set][slot].stamp) slot = i;
  }
  residents[set][slot].line = line;
  residents[set][slot].stamp = clock_tick;
  residents[set][slot].valid = true;
}

bool is_resident(int set, uint64_t line) {
  for (int i = 0; i < RESIDENTS_PER_SET; ++i)
    if (residents[set][i].valid && residents[set][i].line == line) return true;
  return false;
}

void clear_token(Token *tokens, uint64_t line) {
  for (int i = 0; i < TOKEN_COUNT; ++i)
    if (tokens[i].valid && tokens[i].line == line) tokens[i].valid = false;
}

bool has_token(Token *tokens, uint64_t line) {
  for (int i = 0; i < TOKEN_COUNT; ++i) {
    if (tokens[i].valid && tokens[i].expires <= clock_tick) tokens[i].valid = false;
    if (tokens[i].valid && tokens[i].line == line) return true;
  }
  return false;
}

void add_token(Token *tokens, uint64_t line, uint64_t lifetime) {
  int slot = -1;
  for (int i = 0; i < TOKEN_COUNT; ++i) {
    if (tokens[i].valid && tokens[i].line == line) {
      slot = i;
      break;
    }
    if ((!tokens[i].valid || tokens[i].expires <= clock_tick) && slot < 0) slot = i;
  }
  if (slot < 0) {
    slot = 0;
    for (int i = 1; i < TOKEN_COUNT; ++i)
      if (tokens[i].expires < tokens[slot].expires) slot = i;
  }
  tokens[slot].line = line;
  tokens[slot].expires = clock_tick + lifetime;
  tokens[slot].valid = true;
}

void expire_old_records() {
  for (int s = 0; s < 64; ++s) {
    for (int i = 0; i < RECORDS_PER_SET; ++i) {
      if (displaced[s][i].valid && clock_tick - displaced[s][i].last_seen > 200000)
        displaced[s][i].valid = false;
    }
  }
}
}

void pf_init() {
  memset(displaced, 0, sizeof(displaced));
  memset(ways, 0, sizeof(ways));
  memset(residents, 0, sizeof(residents));
  memset(outstanding, 0, sizeof(outstanding));
  memset(pending_demand, 0, sizeof(pending_demand));
  memset(unused_eviction_pressure, 0, sizeof(unused_eviction_pressure));
  clock_tick = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)type;
  ++clock_tick;
  if ((clock_tick & 255) == 0) {
    for (int s = 0; s < 64; ++s)
      if (unused_eviction_pressure[s] > 0) --unused_eviction_pressure[s];
  }
  if ((clock_tick & 4095) == 0) expire_old_records();

  const uint64_t line = addr >> 6;
  const int set = static_cast<int>(line & 63);
  clear_token(outstanding, line);
  clear_token(pending_demand, line);

  if (cache_hit) {
    add_resident(set, line);
    for (int w = 0; w < 12; ++w) {
      WayInfo &wi = ways[set][w];
      if (wi.valid && wi.line == line && useful_prefetch) wi.used = true;
    }
  }
  note_demand(set, line);
  if (!cache_hit) add_token(pending_demand, line, 512);

  int best = -1;
  for (int i = 0; i < RECORDS_PER_SET; ++i) {
    Displaced &r = displaced[set][i];
    if (!r.valid || r.reuse < REUSE_THRESHOLD || r.line == line) continue;
    if (best < 0 || r.reuse > displaced[set][best].reuse ||
        (r.reuse == displaced[set][best].reuse && r.last_seen > displaced[set][best].last_seen))
      best = i;
  }
  if (best < 0) return;

  const uint64_t candidate = displaced[set][best].line;
  if (is_resident(set, candidate) || has_token(outstanding, candidate) ||
      has_token(pending_demand, candidate)) return;

  const int fill_l1 = unused_eviction_pressure[set] >= 3 ? 0 : 1;
  if (prefetch_line(candidate << 6, fill_l1))
    add_token(outstanding, candidate, 2048);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  ++clock_tick;
  if (set < 0 || set >= 64 || way < 0 || way >= 12) return;
  const uint64_t line = addr >> 6;
  WayInfo &slot = ways[set][way];

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    bool unused_prefetch = false;
    bool useful_prefetch = false;
    if (slot.valid && slot.line == old_line && slot.prefetched) {
      unused_prefetch = !slot.used;
      useful_prefetch = slot.used;
    }
    record_eviction(set, old_line, unused_prefetch, useful_prefetch);
    remove_resident(set, old_line);
  }

  slot.line = line;
  slot.prefetched = prefetch != 0;
  slot.used = false;
  slot.valid = true;
  add_resident(set, line);
  clear_token(outstanding, line);
  clear_token(pending_demand, line);
}