#include "pf_api.h"
#include <climits>

namespace {
#define LATENCY_SAFETY_EVENTS 2

constexpr int TRACE_SIZE = 128;
constexpr int MAX_MOTIF = 12;
constexpr int MOTIF_SLOTS = 32;
constexpr int REQUEST_SLOTS = 256;

struct TraceEntry {
  uint16_t set;
  uint64_t line;
};

struct Motif {
  uint8_t len;
  uint8_t base;
  uint8_t sets[MAX_MOTIF];
  uint8_t stable[MAX_MOTIF];
  uint64_t lines[MAX_MOTIF];
  uint64_t last_seen;
  bool valid;
};

// state: 0 empty, 1 accepted request awaiting fill, 2 resident prefetch.
struct Request {
  uint64_t line;
  uint64_t issue_event;
  uint8_t state;
  bool used;
};

TraceEntry trace_buf[TRACE_SIZE];
Motif motifs[MOTIF_SLOTS];
Request requests[REQUEST_SLOTS];
uint64_t load_events = 0;
uint32_t latency_q8 = 4U * 256U;
uint8_t utility_q8 = 128;

uint64_t trace_set(uint64_t index) {
  return trace_buf[index % TRACE_SIZE].set;
}

uint64_t trace_line(uint64_t index) {
  return trace_buf[index % TRACE_SIZE].line;
}

int find_request(uint64_t line) {
  for (int i = 0; i < REQUEST_SLOTS; ++i) {
    if (requests[i].state != 0 && requests[i].line == line)
      return i;
  }
  return -1;
}

void erase_request(int index) {
  if (index >= 0 && index < REQUEST_SLOTS)
    requests[index].state = 0;
}

void reward_useful() {
  int value = static_cast<int>(utility_q8) + 10;
  utility_q8 = static_cast<uint8_t>(value > 255 ? 255 : value);
}

void penalize_useless() {
  utility_q8 = static_cast<uint8_t>(utility_q8 > 7 ? utility_q8 - 7 : 0);
}

int allocate_request(uint64_t line) {
  int slot = -1;
  uint64_t oldest = UINT64_MAX;
  for (int i = 0; i < REQUEST_SLOTS; ++i) {
    if (requests[i].state == 0) {
      slot = i;
      break;
    }
    if (requests[i].issue_event < oldest) {
      oldest = requests[i].issue_event;
      slot = i;
    }
  }
  if (slot >= 0) {
    requests[slot].line = line;
    requests[slot].issue_event = load_events;
    requests[slot].state = 1;
    requests[slot].used = false;
  }
  return slot;
}

int find_or_create_motif(const uint8_t *sets, int len, uint8_t base) {
  int free_slot = -1;
  int oldest_slot = 0;
  uint64_t oldest_seen = UINT64_MAX;
  for (int i = 0; i < MOTIF_SLOTS; ++i) {
    Motif &m = motifs[i];
    if (!m.valid) {
      if (free_slot < 0) free_slot = i;
      continue;
    }
    if (m.len == len && m.base == base) {
      bool same = true;
      for (int p = 0; p < len; ++p) {
        if (m.sets[p] != sets[p]) {
          same = false;
          break;
        }
      }
      if (same) return i;
    }
    if (m.last_seen < oldest_seen) {
      oldest_seen = m.last_seen;
      oldest_slot = i;
    }
  }
  int slot = free_slot >= 0 ? free_slot : oldest_slot;
  Motif &m = motifs[slot];
  memset(&m, 0, sizeof(m));
  m.valid = true;
  m.len = static_cast<uint8_t>(len);
  m.base = base;
  for (int p = 0; p < len; ++p) m.sets[p] = sets[p];
  return slot;
}

void learn_motifs(uint64_t now) {
  uint8_t pattern[MAX_MOTIF];
  uint64_t earlier[MAX_MOTIF];
  uint64_t newer[MAX_MOTIF];
  for (int len = 2; len <= MAX_MOTIF; ++len) {
    if (now + 1 < static_cast<uint64_t>(2 * len)) continue;
    uint64_t start = now + 1 - static_cast<uint64_t>(2 * len);
    bool repeated = true;
    bool distinct_sets = false;
    uint8_t first_set = static_cast<uint8_t>(trace_set(start));
    for (int p = 0; p < len; ++p) {
      uint8_t a = static_cast<uint8_t>(trace_set(start + p));
      uint8_t b = static_cast<uint8_t>(trace_set(start + len + p));
      pattern[p] = a;
      earlier[p] = trace_line(start + p);
      newer[p] = trace_line(start + len + p);
      if (a != b) repeated = false;
      if (a != first_set) distinct_sets = true;
    }
    if (!repeated || !distinct_sets) continue;

    uint8_t base = static_cast<uint8_t>(start % static_cast<uint64_t>(len));
    int slot = find_or_create_motif(pattern, len, base);
    Motif &m = motifs[slot];
    for (int p = 0; p < len; ++p) {
      if (m.stable[p] == 0) {
        m.stable[p] = (earlier[p] == newer[p]) ? 2 : 1;
      } else if (m.lines[p] == newer[p]) {
        if (m.stable[p] < 15) ++m.stable[p];
      } else {
        m.stable[p] = 1;
      }
      m.lines[p] = newer[p];
    }
    m.last_seen = now;
  }
}

bool was_selected(const uint64_t *selected, int count, uint64_t line) {
  for (int i = 0; i < count; ++i)
    if (selected[i] == line) return true;
  return false;
}

void replay_from_motifs(uint64_t now) {
  if (now + 1 < static_cast<uint64_t>(2 * MAX_MOTIF)) return;
  int lead = static_cast<int>((latency_q8 + 255U) / 256U) + LATENCY_SAFETY_EVENTS;
  if (lead < 1) lead = 1;
  int width = utility_q8 >= 144 ? 2 : 1;
  uint64_t selected[2] = {0, 0};
  int selected_count = 0;

  for (int attempt = 0; attempt < width; ++attempt) {
    int best_motif = -1;
    int best_pos = -1;
    int best_distance = INT_MAX;
    int best_stability = -1;

    for (int i = 0; i < MOTIF_SLOTS; ++i) {
      Motif &m = motifs[i];
      if (!m.valid || m.len < 2) continue;
      if (now - m.last_seen > static_cast<uint64_t>(2 * m.len)) continue;
      int len = m.len;
      int phase = static_cast<int>(((now % static_cast<uint64_t>(len)) + len - m.base) % len);
      if (trace_set(now) != m.sets[phase]) continue;

      for (int q = 0; q < len; ++q) {
        if (q == phase || m.stable[q] < 2) continue;
        uint64_t line = m.lines[q];
        if (line == 0 || find_request(line) >= 0 || was_selected(selected, selected_count, line)) continue;

        int distance = (q - phase + len) % len;
        if (distance == 0) distance = len;
        // If a single cycle is too short for the observed arrival time, schedule
        // the recurrence farther out rather than reverting to a fixed lead.
        int cycles = 0;
        while (distance < lead && cycles < 4) {
          distance += len;
          ++cycles;
        }
        if (distance < lead || distance > 4 * len) continue;

        if (distance < best_distance ||
            (distance == best_distance && static_cast<int>(m.stable[q]) > best_stability)) {
          best_distance = distance;
          best_stability = m.stable[q];
          best_motif = i;
          best_pos = q;
        }
      }
    }

    if (best_motif < 0 || best_pos < 0) break;
    Motif &m = motifs[best_motif];
    uint64_t line = m.lines[best_pos];
    int fill_l1 = best_distance <= lead + static_cast<int>(m.len) ? 1 : 0;
    if (prefetch_line(line << 6, fill_l1) == 0) break;
    allocate_request(line);
    selected[selected_count++] = line;
  }
}
} // namespace

void pf_init() {
  memset(trace_buf, 0, sizeof(trace_buf));
  memset(motifs, 0, sizeof(motifs));
  memset(requests, 0, sizeof(requests));
  load_events = 0;
  latency_q8 = 4U * 256U;
  utility_q8 = 128;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type) {
  (void)ip;
  (void)cache_hit;
  (void)type;
  uint64_t now = load_events++;
  uint64_t line = addr >> 6;
  uint16_t set = static_cast<uint16_t>(line & 63U);
  trace_buf[now % TRACE_SIZE].set = set;
  trace_buf[now % TRACE_SIZE].line = line;

  if (useful_prefetch) {
    reward_useful();
    int r = find_request(line);
    if (r >= 0) requests[r].used = true;
  }

  learn_motifs(now);
  replay_from_motifs(now);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr) {
  (void)set;
  (void)way;
  uint64_t line = addr >> 6;

  if (evicted_addr != 0) {
    int old = find_request(evicted_addr >> 6);
    if (old >= 0) {
      if (requests[old].state == 2 && !requests[old].used) penalize_useless();
      erase_request(old);
    }
  }

  int r = find_request(line);
  if (prefetch) {
    if (r < 0) r = allocate_request(line);
    if (r >= 0) {
      uint64_t elapsed = load_events >= requests[r].issue_event
                             ? load_events - requests[r].issue_event
                             : 1;
      if (elapsed == 0) elapsed = 1;
      if (elapsed > 64) elapsed = 64;
      uint32_t sample_q8 = static_cast<uint32_t>(elapsed) * 256U;
      latency_q8 = (7U * latency_q8 + sample_q8) / 8U;
      requests[r].state = 2;
    }
  } else if (r >= 0) {
    // A demand fill supersedes a tracked outstanding prefetch for this line.
    requests[r].state = 2;
    requests[r].used = true;
  }
}