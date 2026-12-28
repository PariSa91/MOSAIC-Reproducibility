#include "pf_api.h"

#define TOKEN_WINDOW 48

namespace {
constexpr int TOKEN_COUNT = 128;
constexpr int SUCCESSOR_COUNT = 8;
constexpr int REQUEST_COUNT = 512;
constexpr int L1_SETS = 64;
constexpr int L1_WAYS = 12;
constexpr int EPISODE_MISS_LIMIT = 6;
constexpr int EPISODE_REQUEST_LIMIT = 8;

struct Successor {
  uint32_t last_episode;
  uint8_t pc_class;
  uint8_t offset;
  uint8_t support;
  uint8_t issued;
  uint8_t useful;
  uint8_t unused;
  uint8_t valid;
};

struct Token {
  uint16_t tag;
  uint8_t valid;
  uint32_t episode;
  Successor successors[SUCCESSOR_COUNT];
};

struct Request {
  uint64_t line;
  uint32_t age;
  uint16_t token_tag;
  uint8_t token_index;
  uint8_t successor_index;
  uint8_t state; // 0 empty, 1 accepted/pending, 2 filled in L1
};

Token tokens[TOKEN_COUNT];
Request requests[REQUEST_COUNT];
uint64_t resident[L1_SETS * L1_WAYS];
uint32_t load_clock;
uint32_t decay_clock;
uint32_t global_episode;
int active_token;
uint16_t active_tag;
uint32_t active_episode;
int active_left;
int active_misses;
int active_requests;

inline uint32_t mix32(uint64_t x) {
  x ^= x >> 17;
  x *= 0x9e3779b97f4a7c15ULL;
  x ^= x >> 29;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 32;
  return static_cast<uint32_t>(x);
}

inline uint8_t pc_class(uint64_t ip) {
  return static_cast<uint8_t>(mix32(ip) & 63u);
}

inline uint16_t make_token_tag(uint64_t line, uint8_t pc) {
  const uint16_t set_group = static_cast<uint16_t>((line & 63u) >> 3);
  return static_cast<uint16_t>((set_group << 6) | pc);
}

inline int token_index(uint16_t tag) {
  return static_cast<int>(mix32(tag ^ 0x6a09e667ULL) % TOKEN_COUNT);
}

inline int request_index(uint64_t line) {
  return static_cast<int>(mix32(line ^ 0x517cc1b727220a95ULL) & (REQUEST_COUNT - 1));
}

inline void sat_inc(uint8_t &v) {
  if (v != 255) ++v;
}

int find_request(uint64_t line) {
  const int index = request_index(line);
  Request &r = requests[index];
  if (r.state == 0 || r.line != line) return -1;
  if (static_cast<uint32_t>(load_clock - r.age) > 2048) {
    r.state = 0;
    return -1;
  }
  return index;
}

bool is_resident(uint64_t line) {
  const int set = static_cast<int>(line & (L1_SETS - 1));
  const uint64_t encoded = line + 1;
  const int base = set * L1_WAYS;
  for (int way = 0; way < L1_WAYS; ++way)
    if (resident[base + way] == encoded) return true;
  return false;
}

int get_successor(Token &t, uint8_t pc, uint8_t offset) {
  int empty = -1;
  int weakest = 0;
  for (int i = 0; i < SUCCESSOR_COUNT; ++i) {
    Successor &s = t.successors[i];
    if (s.valid && s.pc_class == pc && s.offset == offset) return i;
    if (!s.valid && empty < 0) empty = i;
    if (t.successors[i].support < t.successors[weakest].support) weakest = i;
  }
  const int slot = empty >= 0 ? empty : weakest;
  t.successors[slot] = Successor{};
  t.successors[slot].valid = 1;
  t.successors[slot].pc_class = pc;
  t.successors[slot].offset = offset;
  return slot;
}

void open_episode(uint64_t line, uint8_t pc) {
  const uint16_t tag = make_token_tag(line, pc);
  const int index = token_index(tag);
  Token &t = tokens[index];
  if (!t.valid || t.tag != tag) {
    t = Token{};
    t.valid = 1;
    t.tag = tag;
  }
  ++global_episode;
  if (global_episode == 0) ++global_episode;
  t.episode = global_episode;
  active_token = index;
  active_tag = tag;
  active_episode = global_episode;
  active_left = TOKEN_WINDOW;
  active_misses = 0;
  active_requests = 0;
}

void train_active_miss(uint8_t pc, uint8_t offset) {
  if (active_token < 0 || active_left <= 0 || active_misses >= EPISODE_MISS_LIMIT) return;
  Token &t = tokens[active_token];
  if (!t.valid || t.tag != active_tag) return;
  const int index = get_successor(t, pc, offset);
  Successor &s = t.successors[index];
  if (s.last_episode != active_episode) {
    s.last_episode = active_episode;
    sat_inc(s.support);
    ++active_misses;
  }
}

void decay_models() {
  for (int t = 0; t < TOKEN_COUNT; ++t) {
    if (!tokens[t].valid) continue;
    for (int i = 0; i < SUCCESSOR_COUNT; ++i) {
      Successor &s = tokens[t].successors[i];
      s.support >>= 1;
      s.issued >>= 1;
      s.useful >>= 1;
      s.unused >>= 1;
      if (s.support == 0 && s.issued == 0 && s.useful == 0 && s.unused == 0)
        s.valid = 0;
    }
  }
}

void note_useful(uint64_t line) {
  const int ri = find_request(line);
  if (ri >= 0) {
    Request &r = requests[ri];
    if (r.state == 2 && r.token_index < TOKEN_COUNT && r.successor_index < SUCCESSOR_COUNT) {
      Token &t = tokens[r.token_index];
      if (t.valid && t.tag == r.token_tag) {
        Successor &s = t.successors[r.successor_index];
        if (s.valid) sat_inc(s.useful);
      }
    }
    r.state = 0;
  }
}

void issue_candidate(uint64_t line, uint8_t current_pc) {
  if (active_token < 0 || active_left <= 0 || active_requests >= EPISODE_REQUEST_LIMIT) return;
  Token &t = tokens[active_token];
  if (!t.valid || t.tag != active_tag) return;

  const uint64_t page_base = line & ~uint64_t(63);
  int best = -1;
  int best_score = -1;
  uint64_t best_line = 0;

  for (int i = 0; i < SUCCESSOR_COUNT; ++i) {
    const Successor &s = t.successors[i];
    if (!s.valid || s.support < 2) continue;
    if (s.unused > static_cast<unsigned>(s.support + 1)) continue;
    if (s.issued >= 6 && s.useful == 0 && s.unused >= 2) continue;

    const uint64_t target = page_base + s.offset;
    if (target == line || is_resident(target) || find_request(target) >= 0) continue;

    const int score = 8 * static_cast<int>(s.support) +
                      5 * static_cast<int>(s.useful) -
                      7 * static_cast<int>(s.unused) +
                      (s.pc_class == current_pc ? 5 : 0);
    if (score < 15) continue;
    if (s.pc_class != current_pc && s.support < 4) continue;
    if (score > best_score) {
      best_score = score;
      best = i;
      best_line = target;
    }
  }

  if (best < 0) return;
  Successor &s = t.successors[best];
  const bool strong = s.support >= 3 && s.useful > 0 && s.useful >= s.unused;
  const int fill_l1 = strong ? 1 : 0;
  if (prefetch_line(best_line << 6, fill_l1) == 0) return;

  Request &r = requests[request_index(best_line)];
  r.line = best_line;
  r.age = load_clock;
  r.token_tag = active_tag;
  r.token_index = static_cast<uint8_t>(active_token);
  r.successor_index = static_cast<uint8_t>(best);
  r.state = 1;
  sat_inc(s.issued);
  ++active_requests;
}
} // namespace

void pf_init() {
  memset(tokens, 0, sizeof(tokens));
  memset(requests, 0, sizeof(requests));
  memset(resident, 0, sizeof(resident));
  load_clock = 0;
  decay_clock = 0;
  global_episode = 0;
  active_token = -1;
  active_tag = 0;
  active_episode = 0;
  active_left = 0;
  active_misses = 0;
  active_requests = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)type;
  ++load_clock;
  if (++decay_clock >= 4096) {
    decay_clock = 0;
    decay_models();
  }

  const uint64_t line = addr >> 6;
  const uint8_t pc = pc_class(ip);

  if (useful_prefetch) {
    note_useful(line);
    open_episode(line, pc);
  } else {
    const int ri = find_request(line);
    if (!cache_hit && ri >= 0 && requests[ri].state == 1) requests[ri].state = 0;
    if (active_token >= 0 && active_left > 0) {
      if (!cache_hit) train_active_miss(pc, static_cast<uint8_t>(line & 63));
      --active_left;
      if (active_left == 0) active_token = -1;
    }
  }

  issue_candidate(line, pc);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  const uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    const int ri = find_request(old_line);
    if (ri >= 0) {
      Request &r = requests[ri];
      if (r.state == 2 && r.token_index < TOKEN_COUNT && r.successor_index < SUCCESSOR_COUNT) {
        Token &t = tokens[r.token_index];
        if (t.valid && t.tag == r.token_tag) {
          Successor &s = t.successors[r.successor_index];
          if (s.valid) {
            sat_inc(s.unused);
            if (active_token == r.token_index && active_tag == r.token_tag) {
              active_left = active_left > 8 ? active_left - 8 : 0;
              if (s.unused > static_cast<unsigned>(s.useful + 2)) {
                active_left = 0;
                active_token = -1;
              }
            }
          }
        }
        r.state = 0;
      }
    }
  }

  if (set >= 0 && set < L1_SETS && way >= 0 && way < L1_WAYS)
    resident[set * L1_WAYS + way] = line + 1;

  const int ri = find_request(line);
  if (prefetch) {
    if (ri >= 0) requests[ri].state = 2;
  } else if (ri >= 0) {
    requests[ri].state = 0;
  }
}