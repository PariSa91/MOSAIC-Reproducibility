#include "pf_api.h"

namespace {
constexpr uint32_t REC_SIZE = 512;
constexpr uint32_t IP_SIZE = 512;
constexpr uint32_t HIST_SIZE = 128;
constexpr uint32_t PHASES = 4;
constexpr uint64_t MAX_INTERVAL = 65535;

struct Model {
  uint32_t interval;
  uint8_t confidence;
};
struct RecEntry {
  uint64_t line;
  uint64_t last;
  uint64_t due;
  uint64_t target;
  uint8_t valid;
  uint8_t resident;
  uint8_t pending;
  uint8_t lead;
  Model model[PHASES + 1]; // last entry is the unconditioned recurrence model
};
struct IpEntry {
  uint64_t tag;
  uint64_t last_line;
  int64_t stride;
  uint8_t valid;
};

RecEntry rec[REC_SIZE];
IpEntry iptab[IP_SIZE];
uint8_t set_hist[HIST_SIZE];
uint64_t accesses;
uint32_t hist_count;
uint8_t detected_period;
uint8_t period_confidence;

uint32_t hash64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return static_cast<uint32_t>(x);
}

uint32_t rec_index(uint64_t line) { return hash64(line) & (REC_SIZE - 1); }

uint8_t phase_period() {
  return (detected_period != 0 && period_confidence >= 2) ? detected_period : 1;
}

uint8_t current_phase_bucket() {
  const uint32_t p = phase_period();
  const uint32_t phase = static_cast<uint32_t>((accesses - 1) % p);
  return static_cast<uint8_t>((phase * PHASES) / p);
}

void detect_set_period() {
  set_hist[hist_count & (HIST_SIZE - 1)] = static_cast<uint8_t>((set_hist[hist_count & (HIST_SIZE - 1)]));
  if ((hist_count & 31u) != 0 || hist_count < 16) return;

  uint8_t best = 0;
  for (uint32_t p = 1; p <= 16; ++p) {
    if (hist_count < 4 * p) continue;
    uint32_t mismatches = 0;
    for (uint32_t i = 0; i < p; ++i) {
      const uint8_t newest = set_hist[(hist_count - 1 - i) & (HIST_SIZE - 1)];
      for (uint32_t r = 1; r <= 3; ++r) {
        if (set_hist[(hist_count - 1 - i - r * p) & (HIST_SIZE - 1)] != newest)
          ++mismatches;
      }
    }
    const uint32_t allowance = std::max<uint32_t>(1, p / 8);
    if (mismatches <= allowance) { best = static_cast<uint8_t>(p); break; }
  }
  if (best == detected_period && best != 0) {
    if (period_confidence < 7) ++period_confidence;
  } else {
    detected_period = best;
    period_confidence = best ? 1 : 0;
  }
}

void train_model(Model &m, uint64_t sample) {
  sample = std::min<uint64_t>(sample, MAX_INTERVAL);
  if (sample == 0) return;
  if (m.interval == 0) {
    m.interval = static_cast<uint32_t>(sample);
    m.confidence = 1;
    return;
  }
  const uint32_t old = m.interval;
  const uint32_t delta = sample > old ? static_cast<uint32_t>(sample - old)
                                      : static_cast<uint32_t>(old - sample);
  const uint32_t tolerance = std::max<uint32_t>(2, old / 6);
  if (delta <= tolerance) {
    m.interval = static_cast<uint32_t>((3ULL * old + sample + 2) / 4);
    if (m.confidence < 7) ++m.confidence;
  } else {
    // Move quickly after a workload phase or recurrence-rate change.
    m.interval = static_cast<uint32_t>((old + sample + 1) / 2);
    if (m.confidence > 1) --m.confidence;
  }
}

RecEntry &get_rec(uint64_t line) {
  RecEntry &e = rec[rec_index(line)];
  if (!e.valid || e.line != line) {
    memset(&e, 0, sizeof(e));
    e.valid = 1;
    e.line = line;
    e.lead = 4;
  }
  return e;
}

void update_line_model(RecEntry &e, uint64_t now, uint8_t phase) {
  if (e.last != 0 && now > e.last) {
    const uint64_t delta = now - e.last;
    train_model(e.model[PHASES], delta);
    train_model(e.model[phase], delta);
  }
  e.last = now;
}

Model &choose_model(RecEntry &e, uint8_t phase) {
  Model &conditioned = e.model[phase];
  if (phase_period() > 1 && period_confidence >= 2 && conditioned.confidence >= 2)
    return conditioned;
  return e.model[PHASES];
}

void schedule_recurrence(RecEntry &e, uint64_t now, uint8_t phase) {
  if (e.pending) return;
  Model &m = choose_model(e, phase);
  if (m.confidence < 2 || m.interval < 3) return;
  uint64_t lead = std::min<uint64_t>(e.lead, m.interval - 1);
  if (lead < 1) lead = 1;
  const uint64_t target = now + m.interval;
  const uint64_t issue = target > lead ? target - lead : now + 1;
  e.target = target;
  e.due = std::max<uint64_t>(now + 1, issue);
}

void issue_due(uint64_t now) {
  int issued = 0;
  for (uint32_t i = 0; i < REC_SIZE && issued < 2; ++i) {
    RecEntry &e = rec[i];
    if (!e.valid || e.pending || e.due == 0 || e.due > now) continue;
    if (now >= e.target) { e.due = 0; continue; }
    if (e.resident) { e.due = 0; continue; }
    if (prefetch_line(e.line << 6, 1) != 0) {
      e.pending = 1;
      e.due = 0;
      ++issued;
    } else {
      // Retry on a later demand call, but do not spin on a full request queue.
      e.due = now + 1;
    }
  }
}

void stride_fallback(uint64_t line, uint64_t ip) {
  IpEntry &e = iptab[hash64(ip) & (IP_SIZE - 1)];
  if (!e.valid || e.tag != ip) {
    e.valid = 1; e.tag = ip; e.last_line = line; e.stride = 0; return;
  }
  const int64_t stride = static_cast<int64_t>(line) - static_cast<int64_t>(e.last_line);
  if (stride != 0) {
    if (stride == e.stride) {
      const int64_t candidate = static_cast<int64_t>(line) + stride;
      if (candidate >= 0 && (static_cast<uint64_t>(candidate) >> 6) == (line >> 6))
        prefetch_line(static_cast<uint64_t>(candidate) << 6, 1);
    }
    e.stride = stride;
  }
  e.last_line = line;
}
} // namespace

void pf_init() {
  memset(rec, 0, sizeof(rec));
  memset(iptab, 0, sizeof(iptab));
  memset(set_hist, 0, sizeof(set_hist));
  accesses = 0;
  hist_count = 0;
  detected_period = 0;
  period_confidence = 0;
}

void pf_operate(uint64_t addr, uint64_t ip, int cache_hit,
                int useful_prefetch, int type) {
  (void)type;
  const uint64_t line = addr >> 6;
  ++accesses;
  set_hist[hist_count & (HIST_SIZE - 1)] = static_cast<uint8_t>(line & 63u);
  ++hist_count;
  detect_set_period();

  const uint8_t phase = current_phase_bucket();
  RecEntry &e = get_rec(line);
  if (useful_prefetch) {
    e.pending = 0;
    e.resident = 1;
    if (e.lead > 1) --e.lead;
  } else if (e.pending && !cache_hit) {
    // A demand that arrives before the prefetched line is usable was late.
    e.pending = 0;
    e.resident = 0;
    e.lead = static_cast<uint8_t>(std::min<int>(24, e.lead + 3));
  } else {
    e.resident = cache_hit ? 1 : 0;
  }

  update_line_model(e, accesses, phase);
  schedule_recurrence(e, accesses, phase);

  // The recurrence mechanism is the primary chooser; stride supplies limited
  // coverage for PCs/lines before recurrence history has matured.
  issue_due(accesses);
  stride_fallback(line, ip);
}

void pf_fill(uint64_t addr, int set, int way, int prefetch,
             uint64_t evicted_addr) {
  (void)set; (void)way; (void)prefetch;
  const uint64_t line = addr >> 6;
  RecEntry &e = rec[rec_index(line)];
  if (e.valid && e.line == line) {
    e.resident = 1;
    e.pending = 0;
  }
  if (evicted_addr != 0) {
    const uint64_t old_line = evicted_addr >> 6;
    RecEntry &old = rec[rec_index(old_line)];
    if (old.valid && old.line == old_line) old.resident = 0;
  }
}