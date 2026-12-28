"""Shared evaluator for the prefetcher searches (all six methods import this file unchanged).
   python3 pfeval.py init                 -> builds the references, writes ref.json
   python3 pfeval.py score <file.cc>      -> JSON metrics of one prefetcher
Metrics (measured window, fast replay harness, see PROTOCOL_PREFETCH.md):
   ipc        model IPC
   gain       model IPC change in % over the IP-stride reference          (performance metric of topk, replay, got and V8)
   gain_none  model IPC change in % over no prefetching
   cov        L1D load misses removed, % of the no-prefetch misses (a late prefetch still counts as a miss)
   covgain    cov minus cov of IP-stride, in points                       (performance metric of V3 and V4)
   acc        prefetched lines used / prefetch requests accepted, %
   ph         the same per phase (4 equal phases): gain, covgain, plus raw counters
   inert      True if accepted prefetch requests < 1% of loads
"""
import sys, os, json, re, subprocess
HERE = os.path.dirname(os.path.abspath(__file__))
STREAM = os.environ.get("PF_STREAM", os.path.join(HERE, "streams/450.soplex-247B.pfs"))
WARM, MEAS, NPH = int(os.environ.get("PF_WARM", 2_000_000)), int(os.environ.get("PF_MEAS", 6_000_000)), 4
REF = os.path.join(HERE, "ref.json")
COLS = ["cycles", "loads", "miss", "useful", "late", "issued", "useless", "dropped", "l2miss", "dram"]

CONTRACT = """You design L1 data-cache (L1D) prefetchers for the ChampSim simulator.
Single out-of-order core (352-entry ROB). L1D: 48 KiB, 64 sets, 12 ways, 64-byte lines, LRU. L2: 512 KiB. LLC: 512 KiB, LRU.
There is no other data prefetcher at any level.
Write ONE complete C++17 file that starts with #include "pf_api.h" and defines exactly:
  void pf_init();
  void pf_operate(uint64_t addr, uint64_t ip, int cache_hit, int useful_prefetch, int type);
  void pf_fill(uint64_t addr, int set, int way, int prefetch, uint64_t evicted_addr);
pf_operate is called for every LOAD that reaches the L1D (type is always 0): addr is the physical byte address, ip the PC of the
load, cache_hit is 1 when the line was present, useful_prefetch is 1 on the first demand hit to a line that a prefetch brought in.
pf_fill is called whenever a line is written into the L1D (demand or prefetch, load or store): addr is its address, set and way
its place, prefetch is 1 if a prefetch caused the fill, evicted_addr is the address of the line it displaced (0 if none).
To prefetch, call   int prefetch_line(uint64_t pf_addr, int fill_l1);   from pf_operate. fill_l1 = 1 brings the line into the
L1D, fill_l1 = 0 only into the L2. It returns 0 when the request is refused: at most 8 requests are accepted per pf_operate call
(prefetch queue of 8), and at most 16 L1D misses can be in flight. A prefetched line arrives after the latency of the level that
holds it (about 10 cycles from L2, 30 from the LLC, 160 or more from memory). Memory serves a limited number of lines per unit of
time, so useless prefetches delay demand misses and evict useful lines.
Addresses are physical. The 64 lines of a 4 KiB page are contiguous; neighbouring virtual pages are often but not always
physically adjacent. Metadata budget: 32 KiB in total.
Keep all state and helper functions in an anonymous namespace. Do not define main. No file, network, clock or random-device access.
pf_api.h already includes cstdint, cstdlib, cstring, cmath, algorithm, array and vector."""

def exemplar():
    return ("One working prefetcher, for the interface only (IP-stride, the reference every result is compared with):\n```cpp\n"
            + open(os.path.join(HERE, "refs/ip_stride.cc")).read() + "\n```")

GOAL = "GOAL: maximize IPC on a memory-intensive workload whose L1D misses limit performance."
START = "There is no evaluated prefetcher yet. Design a first prefetcher that should beat the IP-stride reference."

def build(src, exe):
    r = subprocess.run(["g++", "-O2", "-std=c++17", "-w", "-I", os.path.join(HERE, "inc"), "-o", exe, src,
                        os.path.join(HERE, "harness_pf.cc")], capture_output=True, text=True)
    return r.returncode == 0, r.stderr[:3000]

def raw(exe, timeout=90):
    try: r = subprocess.run([exe, STREAM, str(WARM), str(MEAS), str(NPH)], capture_output=True, text=True, errors="replace", timeout=timeout)
    except subprocess.TimeoutExpired: return None, "prefetcher timed out (infinite loop or far too slow)"
    m = re.search(r"^PF (\d+) ([\d.]+) " + " ".join([r"(\d+)"] * 9), r.stdout, re.M)
    ph = re.findall(r"^PHASE \d+ (.*)$", r.stdout, re.M)
    if not m or len(ph) != NPH: return None, f"prefetcher crashed (exit {r.returncode})"
    tot = dict(zip(COLS, [float(m.group(2))] + [int(m.group(i)) for i in range(3, 12)]))
    return dict(tot=tot, ph=[dict(zip(COLS, map(float, p.split()))) for p in ph]), ""

def refs():
    if not os.path.exists(REF):
        out = {}
        for n in ["none", "ip_stride", "next_line"]:
            exe = f"/tmp/pfref_{n}_{os.getpid()}"; ok, err = build(os.path.join(HERE, f"refs/{n}.cc"), exe); assert ok, err
            out[n], e = raw(exe); assert out[n], e; os.remove(exe)
        out["window"] = dict(stream=os.path.basename(STREAM), warm=WARM, meas=MEAS)
        json.dump(out, open(REF, "w"), indent=1)
    return json.load(open(REF))

def derive(x, R):
    """x: raw() output of a candidate. Returns the metrics described in the module docstring."""
    N, S = R["none"], R["ip_stride"]
    def one(c, n, s):
        cov = 100 * (1 - c["miss"] / n["miss"]); covs = 100 * (1 - s["miss"] / n["miss"])
        return dict(gain=100 * (s["cycles"] / c["cycles"] - 1), gain_none=100 * (n["cycles"] / c["cycles"] - 1), cov=cov, covgain=cov - covs,
                    acc=100 * (c["useful"] + c["late"]) / max(1, c["issued"]), late=100 * c["late"] / max(1, c["useful"] + c["late"]),
                    issued=c["issued"], useless=c["useless"], dropped=c["dropped"], dram_miss_change=100 * (c["dram"] / max(1, n["dram"]) - 1))
    t = one(x["tot"], N["tot"], S["tot"])
    t["ipc"] = MEAS / x["tot"]["cycles"]; t["inert"] = x["tot"]["issued"] < 0.01 * x["tot"]["loads"]
    t["ph"] = [one(c, n, s) for c, n, s in zip(x["ph"], N["ph"], S["ph"])]
    return t

def score(src, exe=None):
    exe = exe or f"/tmp/pfs_{os.getpid()}_{abs(hash(src)) % 10**8}"
    ok, err = build(src, exe)
    if not ok: return None, "compile: " + err
    x, err = raw(exe)
    if os.path.exists(exe): os.remove(exe)
    return (derive(x, refs()), "") if x else (None, err)

if __name__ == "__main__":
    if sys.argv[1] == "init": print(json.dumps({k: v["tot"] for k, v in refs().items() if k != "window"}))
    else:
        m, e = score(sys.argv[2]); print(json.dumps(m if m else dict(error=e)))
