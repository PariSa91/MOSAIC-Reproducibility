// Fast evaluator for generated L1D data prefetchers. Replays a compact instruction stream through a first-order
// out-of-order timing model (ROB window, register dependences, bimodal branch redirects) and a three-level cache
// hierarchy with prefetch arrival latency, an L1D prefetch queue, an L1D miss-buffer limit shared by demand and prefetch
// misses, and a memory model with 32 banks, open-row hits and a shared data bus (DDR4-3200 timing of the ChampSim config).
// Usage: harness <stream.pfs> <warmup_instr> <measured_instr> [phases=4]
// Output (line 1): "PF <instr> <cycles> <loads> <l1_load_miss> <useful> <late> <issued: accepted requests that fetched a line> <useless> <dropped> <l2_load_miss> <dram_load_miss>" then "PH c0 c1 .." (cycles per phase) and one "PHASE k ..." row of the same counters per phase.
#include "pf_api.h"
#include <cstdio>
#include <unordered_map>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
namespace hx {
const int L1S = 64, L1W = 12, L2S = 1024, L2W = 8, L3S = 512, L3W = 16, ROB = 352, MSHR = 16, PQ = 8;
const double LAT1 = 5, LAT2 = 15, LAT3 = 35, DRAM_GAP = 10, T_CAS = 60, T_RCD = 60, T_RP = 60, WD = 4, WR = 5, REDIRECT = 5;
#ifndef DWAIT
#define DWAIT 1
#endif
#ifndef PFCAP
#define PFCAP MSHR
#endif
struct Bank { double free = 0; uint64_t row = 0; bool open = false; }; Bank bank[32];
struct L1E { uint64_t line; uint64_t lru; bool valid, pf; };
L1E l1[L1S][L1W];
struct LowC { int S, W; std::vector<uint64_t> tag, lru; uint64_t clk = 0;
  void init(int s, int w) { S = s; W = w; tag.assign((size_t)s * w, ~0ull); lru.assign((size_t)s * w, 0); }
  bool probe(uint64_t line, bool insert) { size_t b = (size_t)(line % S) * W; size_t v = b;
    for (size_t i = b; i < b + W; i++) { if (tag[i] == line) { lru[i] = ++clk; return true; } if (lru[i] < lru[v]) v = i; }
    if (insert) { tag[v] = line; lru[v] = ++clk; } return false; } };
LowC l2, l3;
struct Fly { uint64_t line; double arr; bool pf, used; };
std::vector<Fly> fly;                 // L1D lines in flight (demand and prefetch)
struct PQE { uint64_t line; };
std::vector<PQE> pq;                  // accepted prefetches waiting for a free miss buffer
uint64_t l1clk = 0; double dram_free = 0, tnow = 0; int calls_left = 0;
uint64_t st_loads, st_miss, st_useful, st_late, st_issued, st_useless, st_dropped, st_l2miss, st_dram;
bool measuring = false;
std::unordered_map<uint64_t, uint64_t> pagemap; uint64_t next_pp = 0x1000;
inline uint64_t v2p(uint64_t v) { auto it = pagemap.find(v >> 12); if (it == pagemap.end()) it = pagemap.emplace(v >> 12, next_pp++).first; return (it->second << 12) | (v & 4095); }
inline int l1find(uint64_t line) { int s = (int)(line % L1S); for (int w = 0; w < L1W; w++) if (l1[s][w].valid && l1[s][w].line == line) return w; return -1; }
inline int flyfind(uint64_t line) { for (size_t i = 0; i < fly.size(); i++) if (fly[i].line == line) return (int)i; return -1; }
// latency of fetching a line that misses the L1D at time t; fills lower levels
inline double below(uint64_t line, double t, int* lvl) {
  if (l2.probe(line, true)) { *lvl = 2; return LAT2; }
  if (l3.probe(line, true)) { *lvl = 3; return LAT3; }
  *lvl = 4;                                   // memory: 32 banks, one request per bank at a time, open-row hits are faster, shared data bus
  Bank& b = bank[line & 31]; uint64_t row = line >> 12; double s = std::max(t + LAT3, b.free);
  double done = s + (b.open && b.row == row ? T_CAS : b.open ? T_RP + T_RCD + T_CAS : T_RCD + T_CAS);
  double ds = std::max(done, dram_free); dram_free = ds + DRAM_GAP; b.free = ds + DRAM_GAP; b.open = true; b.row = row;
  return b.free - t; }
void l1fill(uint64_t line, bool pf) {
  int s = (int)(line % L1S), v = 0;
  for (int w = 0; w < L1W; w++) { if (!l1[s][w].valid) { v = w; break; } if (l1[s][w].lru < l1[s][v].lru) v = w; }
  uint64_t ev = 0; if (l1[s][v].valid) { ev = l1[s][v].line << 6; if (l1[s][v].pf && measuring) st_useless++; }
  l1[s][v] = {line, ++l1clk, true, pf};
  pf_fill(line << 6, s, v, pf ? 1 : 0, ev);
}
void start_pf(uint64_t line, double t) { int lvl; double L = below(line, t, &lvl); fly.push_back({line, t + L, true, false}); }
void advance(double t) {               // deliver arrivals up to time t, oldest first, and drain the prefetch queue
  for (;;) { int b = -1; for (size_t i = 0; i < fly.size(); i++) if (fly[i].arr <= t && (b < 0 || fly[i].arr < fly[b].arr)) b = (int)i;
    if (b < 0) break; Fly f = fly[b]; fly[b] = fly.back(); fly.pop_back(); l1fill(f.line, f.pf && !f.used);
    while (!pq.empty() && (int)fly.size() < PFCAP) { uint64_t ln = pq.front().line; pq.erase(pq.begin()); if (l1find(ln) < 0 && flyfind(ln) < 0) start_pf(ln, f.arr); } }
}
}
using namespace hx;
int prefetch_line(uint64_t pf_addr, int fill_l1) {
  uint64_t line = pf_addr >> 6;
  if (calls_left <= 0 || (int)pq.size() >= PQ) { if (measuring) st_dropped++; return 0; }
  calls_left--;
  if (l1find(line) >= 0 || flyfind(line) >= 0) return 1;                       // already present or on its way: accepted, nothing fetched
  if (!fill_l1) { int lvl; if (!l2.probe(line, false)) { below(line, tnow, &lvl); if (measuring) st_issued++; } return 1; }
  if (measuring) st_issued++;
  if ((int)fly.size() < PFCAP) start_pf(line, tnow); else pq.push_back({line});
  return 1;
}
int main(int argc, char** argv) {
  if (argc < 4) return 2;
  int fd = open(argv[1], O_RDONLY); struct stat sb; fstat(fd, &sb);
  const uint8_t* p = (const uint8_t*)mmap(0, sb.st_size, PROT_READ, MAP_PRIVATE, fd, 0), *end = p + sb.st_size;
  uint64_t warm = strtoull(argv[2], 0, 10), meas = strtoull(argv[3], 0, 10); int NPH = argc > 4 ? atoi(argv[4]) : 4;
  memset(l1, 0, sizeof(l1)); l2.init(L2S, L2W); l3.init(L3S, L3W); pf_init();
  std::vector<double> rob(ROB, 0.0); double regr[256]; for (double& r : regr) r = 0; std::vector<uint8_t> bim(16384, 2);
  double d = 0, rprev = 0, feblock = 0, t0 = 0; std::vector<std::array<double,10>> phase;
  for (uint64_t i = 0; p + 16 <= end && i < warm + meas; i++) {
    uint64_t ip; memcpy(&ip, p, 8); const uint8_t* dr = p + 8, *sr = p + 10; uint8_t fl = p[14], nm = p[15]; int nl = nm & 15, ns = nm >> 4;
    const uint8_t* ap = p + 16; p += 16 + 8 * (nl + ns);
    if (i == warm) { measuring = true; t0 = d; st_loads = st_miss = st_useful = st_late = st_issued = st_useless = st_dropped = st_l2miss = st_dram = 0; }
    d = std::max(std::max(d + 1.0 / WD, rob[i % ROB]), feblock);
    advance(d);
    double ready = d; for (int k = 0; k < 4; k++) if (sr[k]) ready = std::max(ready, regr[sr[k]]);
    double done = ready + 1;
    for (int k = 0; k < nl + ns; k++) {
      uint64_t va; memcpy(&va, ap + 8 * k, 8); uint64_t pa = v2p(va), line = pa >> 6; bool load = k < nl; double lat = LAT1; int hit = 0, useful = 0;
      int w = l1find(line);
      if (w >= 0) { L1E& e = l1[line % L1S][w]; e.lru = ++l1clk; hit = 1; if (e.pf) { e.pf = false; useful = 1; if (measuring && load) st_useful++; } }
      else { int f = flyfind(line);
        if (f >= 0) { lat = std::max(fly[f].arr - ready, 0.0) + LAT1; if (fly[f].pf && !fly[f].used) { fly[f].used = true; if (measuring && load) st_late++; } }
        else { int lvl; double st = ready;                                  // a demand miss waits for a free miss buffer
          { std::vector<double> a; for (auto& f : fly) if (f.arr > ready) a.push_back(f.arr);
            if (DWAIT && (int)a.size() >= MSHR) { size_t k = a.size() - MSHR; std::nth_element(a.begin(), a.begin() + k, a.end()); st = a[k]; } }
          lat = (st - ready) + below(line, st, &lvl); fly.push_back({line, ready + lat, false, false}); if (measuring && load) { if (lvl >= 3) st_l2miss++; if (lvl == 4) st_dram++; } }
        if (measuring && load) st_miss++; }
      if (load) { if (measuring) st_loads++; done = std::max(done, ready + lat); tnow = ready; calls_left = PQ; pf_operate(pa, ip, hit, useful, 0); calls_left = 0; }
    }
    for (int k = 0; k < 2; k++) if (dr[k]) regr[dr[k]] = done;
    if (fl & 1) { uint8_t& c = bim[(ip ^ (ip >> 14)) & 16383]; bool tk = fl & 2; if ((c >= 2) != tk) feblock = done + REDIRECT; if (tk) { if (c < 3) c++; } else if (c > 0) c--; }
    rprev = std::max(rprev + 1.0 / WR, done); rob[i % ROB] = rprev;
    if (measuring && NPH > 0 && (i - warm + 1) % (meas / NPH) == 0 && (int)phase.size() < NPH) phase.push_back({rprev, (double)st_loads, (double)st_miss, (double)st_useful, (double)st_late, (double)st_issued, (double)st_useless, (double)st_dropped, (double)st_l2miss, (double)st_dram});
  }
  printf("PF %llu %.1f %llu %llu %llu %llu %llu %llu %llu %llu %llu\nPH", (unsigned long long)meas, rprev - t0, (unsigned long long)st_loads, (unsigned long long)st_miss,
         (unsigned long long)st_useful, (unsigned long long)st_late, (unsigned long long)st_issued, (unsigned long long)st_useless, (unsigned long long)st_dropped,
         (unsigned long long)st_l2miss, (unsigned long long)st_dram);
  double prev = t0; for (auto& x : phase) { printf(" %.1f", x[0] - prev); prev = x[0]; } printf("\n");
  std::array<double,10> z{}; z[0] = t0;       // per-phase rows: cycles loads l1_load_miss useful late issued useless dropped l2_load_miss dram_load_miss
  for (size_t k = 0; k < phase.size(); k++) { printf("PHASE %zu", k); for (int j = 0; j < 10; j++) printf(" %.0f", phase[k][j] - z[j]); printf("\n"); z = phase[k]; }
  return 0;
}
