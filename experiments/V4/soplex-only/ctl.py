"""Search controllers for the Figure 2 reproduction. State lives in runs/<chain>/.
   ctl.py propose <method> <rep>          -> JSON LLM request for the next iteration
   ctl.py submit  <method> <rep> <file>   -> compile, simulate, embed, log; returns next action
   ctl.py memory  <method> <rep> <file>   -> apply the distilled lessons
Methods: replay (AlphaEvolve-adapted), topk (FunSearch-adapted), got (Graph-of-Thought), mosaic.
"""
import sys, os, json, re, subprocess, fcntl, time, hashlib, contextlib
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); os.chdir(HERE)
WARM, SIM = 2_000_000, 3_000_000
TRACE = os.path.join(HERE, "../traces/471.omnetpp-188B.12M.champsimtrace.gz")
ITERS, RMAX = int(os.environ.get("ITERS", 25)), 4
B0, EPS, TOPM = 5, 1e-3, 8
FIELDS = ["PRINCIPLES", "DONTS", "KNOBS", "OPEN_Q"]

CONTRACT = """You design last-level-cache (LLC) replacement policies for the ChampSim CRC-2 simulator.
The LLC is 2 MB: 2048 sets, 16 ways, 64-byte lines, single core, no prefetcher.
Write ONE complete C++11 file that starts with #include "../inc/champsim_crc2.h" and defines exactly:
  void InitReplacementState();
  uint32_t GetVictimInSet(uint32_t cpu, uint32_t set, const BLOCK *current_set, uint64_t PC, uint64_t paddr, uint32_t type);
  void UpdateReplacementState(uint32_t cpu, uint32_t set, uint32_t way, uint64_t paddr, uint64_t PC, uint64_t victim_addr, uint32_t type, uint8_t hit);
  void PrintStats_Heartbeat();
  void PrintStats();
GetVictimInSet returns a way in [0,15], or 16 to bypass (never bypass a WRITEBACK). UpdateReplacementState is called
on every hit and every fill. GetVictimInSet is also called while the set still has empty ways: return a way with
current_set[way].valid == false first when one exists. When you bypass, UpdateReplacementState is called with way == 16. Access types: LOAD 0, RFO 1, PREFETCH 2, WRITEBACK 3. Metadata budget: 32 KiB.
Do not define main. No file or network access."""

def exemplar():
    return "One working policy, for the interface only (LRU):\n```cpp\n" + open("baselines/lru.cc").read() + "\n```"

@contextlib.contextmanager
def slot(n=2):
    fs = [open(f"/tmp/simslot{i}", "w") for i in range(n)]
    while True:
        for f in fs:
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                try: yield
                finally: fcntl.flock(f, fcntl.LOCK_UN)
                return
            except BlockingIOError: pass
        time.sleep(0.3)

def build(src, exe):
    r = subprocess.run(["g++", "-O2", "--std=c++11", "-w", "-I", "inc", "-o", exe, src, "harness.cc"],
                       capture_output=True, text=True)
    return r.returncode == 0, r.stderr[:3000]

FIT = json.load(open("replay_fit.json"))
def simulate(exe):
    """Fast evaluator: replays the recorded LLC stream. IPC is a linear fit to demand hit rate (replay_fit.json)."""
    try: r = subprocess.run([exe, "stream.bin", "/dev/null", "31876"], capture_output=True, text=True, errors="replace", timeout=60)
    except subprocess.TimeoutExpired: return None, "policy timed out (infinite loop?)"
    m = re.search(r"REPLAY (\d+) (\d+) (\d+) (\d+)", r.stdout)
    if not m: return None, f"policy crashed or returned an invalid way (exit {r.returncode})"
    ta, th, da, dh = map(int, m.groups())
    return {"ipc": FIT["icpt"] + FIT["slope"] * dh / da, "hr": 100 * th / ta, "load_hr": 100 * dh / da}, ""

def lru_ref():
    if not os.path.exists("runs/baselines_replay.json"):
        os.makedirs("runs", exist_ok=True); out = {}
        for n in ["lru", "shippp", "hawkeye"]:
            build(f"baselines/{n}.cc", f"/tmp/base_{n}"); out[n] = simulate(f"/tmp/base_{n}")[0]
        json.dump(out, open("runs/baselines_replay.json", "w"), indent=1)
    return json.load(open("runs/baselines_replay.json"))["lru"]

class Chain:
    def __init__(s, m, rep):
        s.m, s.dir = m, f"runs/{m}_r{rep}"; os.makedirs(s.dir + "/code", exist_ok=True)
        s.p = s.dir + "/state.json"
        s.s = json.load(open(s.p)) if os.path.exists(s.p) else dict(
            it=0, archive=[], mem={f: [] for f in FIELDS}, b=B0, parent=None, pend=None, grace=0, branch=0, best=-9)
    def save(s):
        t = s.p + ".tmp"; json.dump(s.s, open(t, "w")); os.replace(t, s.p)
    def top(s, k): return sorted(s.s["archive"], key=lambda a: -(a["fit"] if "_n" in s.m else a["ipc"]))[:k]
    def get(s, i): return next(a for a in s.s["archive"] if a["it"] == i)

def show(a, tag):
    return (f"{tag}: {a['name']} | IPC {a['ipc']:.4f} | hit rate {a['hr']:.2f}%\nDescription: {a['desc']}\n```cpp\n{a['code']}\n```")

def mem_block(mem):
    t = {"PRINCIPLES": "Principles learned so far", "DONTS": "Don'ts", "KNOBS": "Knobs tried", "OPEN_Q": "Open questions"}
    return "LONG-TERM MEMORY\n" + "\n".join(f"{t[f]}:\n" + ("\n".join("  - " + x for x in mem[f]) or "  (empty)") for f in FIELDS)

def novelty(mem):
    tried = "; ".join(mem["KNOBS"]) or "none recorded"; oq = "; ".join(mem["OPEN_Q"]) or "none recorded"
    return (f"NOVELTY: mechanism families already tried: {tried}. Untested directions: {oq}. "
            "Identify which mechanism families have been tried and propose a candidate that is structurally distinct: "
            "change the state organisation or the signal source, not only parameters.")

GOAL = "GOAL: maximize IPC on a memory-intensive workload with an LLC bottleneck."
START = "There is no evaluated policy yet. Design a first replacement policy that should beat LRU."

def fitness(ipc, ref, rv):
    """Objective of the *_n variants: performance + (1 - overlap with nearest prior idea) + reviewer novelty."""
    p = max(-1, min(1, (ipc / ref - 1) / 0.03))
    return p + (1 - float(rv["overlap_nearest"])) + (float(rv["novelty"]) - 1) / 4

def review_note(a):
    v = a["rv"]
    return (f"PROGRAM COMMITTEE REVIEW of {a['name']}: novelty {float(v['novelty']):.1f}/5, idea overlap with nearest prior work "
            f"{float(v['overlap_nearest']):.2f}. Mechanism as read from the code: {v['mechanism']} Nearest prior work: {v['nearest_prior']} "
            f"Real difference: {v['delta']}")

NGOAL = ("\n\nOBJECTIVE: the score is IPC plus the novelty of the IDEA as an ISCA/HPCA/MICRO reviewer would judge it. Renaming, retuning, "
         "resizing or combining known pieces scores as known. Use the reviews above: keep what earned novelty, and replace the part the reviewer "
         "found in prior work with a different principle, signal or objective that the code really implements and that affects decisions.")

def tried(c):
    """Ideas this search has already built, as the reviewer read them from code (used by the idea stage of *_n2)."""
    return "\n".join(f"- novelty {float(a['rv']['novelty']):.1f}, overlap {float(a['rv']['overlap_nearest']):.2f} ({a['rv']['nearest_prior'][:60]}): {a['rv']['mechanism'][:260]}"
                     for a in c.s["archive"] if a.get("rv")) or "(none yet)"

def propose(c):
    if c.s.get("memreq"): return dict(action="memory", it=c.s["it"] - 1, text=c.s["memreq"])
    if c.s["it"] >= ITERS: return dict(action="done")
    if c.s["pend"]: return dict(action="generate", it=c.s["it"], kind=c.s["pend"]["kind"], text=c.s["pend"]["text"], tried=tried(c), stall=c.s.get("stall", 0) >= 2)
    s = c.s; N = "_n" in c.m; m = c.m.split("_n")[0]; kind, parents = "start", []
    if m == "replay":
        ps = c.top(5)
        body = START if not ps else ("The best evaluated policies so far, highest IPC first:\n\n" +
            "\n\n".join(show(a, f"Policy {i+1}") for i, a in enumerate(ps)) + "\n\nWrite an improved policy with higher IPC.")
        kind = "replay" if ps else "start"; parents = [a["it"] for a in ps]
    elif m == "topk":
        ps = c.top(2)[::-1]
        body = START if not ps else ("\n\n".join(show(a, f"policy_v{i}") for i, a in enumerate(ps)) +
            f"\n\nWrite policy_v{len(ps)}, an improved version of the policies above.")
        kind = "topk" if ps else "start"; parents = [a["it"] for a in ps]
    elif m == "got":   # one exploration node, then three exploitation children of that branch
        k = s["it"] % 4
        if k == 0 or not s["archive"]:
            bs = c.top(1)
            body = (START if not bs else show(bs[0], "Best policy so far") +
                    "\n\nEXPLORE: propose a new line of thought, a different approach from this policy, that could beat it.")
            kind = "explore"; s["branch"] = s["it"]; parents = [a["it"] for a in bs]
        else:
            br = [a for a in s["archive"] if a["it"] >= s["branch"]] or c.top(1)
            a = max(br, key=lambda a: a["ipc"])
            body = show(a, "Current node") + "\n\nEXPLOIT: refine this node into a policy with higher IPC."
            kind = "exploit"; parents = [a["it"]]
    else:
        mem = s["mem"]
        if not s["archive"]:
            body = mem_block(mem) + "\n\n" + START; kind = "start"
        elif s["b"] <= 0 and len(s["archive"]) >= 2:
            pool = c.top(TOPM); A = pool[0]
            B = (max(pool[1:], key=lambda p: float(p["rv"]["novelty"]) - float(p["rv"]["overlap_nearest"])) if N else
                 max(pool[1:], key=lambda p: 1 - float(np.dot(A["emb"], p["emb"]))))
            body = (mem_block(mem) + "\n\n" + novelty(mem) + "\n\n" + show(A, "PARENT A") + "\n\n" + show(B, "PARENT B") +
                    "\n\nTASK: CROSSOVER. Merge complementary mechanisms. The child must keep identifiable building blocks from both parents.")
            kind = "crossover"; parents = [A["it"], B["it"]]; s["b"] = B0
        else:
            P = c.get(s["parent"])
            body = (mem_block(mem) + "\n\n" + novelty(mem) + "\n\n" + show(P, "PARENT POLICY") +
                    "\n\nTASK: REFINE the parent policy, addressing one or two weaknesses.")
            kind = "exploit"; parents = [P["it"]]
    if N: body += "".join("\n\n" + review_note(c.get(i)) for i in parents) + NGOAL
    text = "\n\n".join([CONTRACT, exemplar(), GOAL, body])
    s["pend"] = dict(kind=kind, parents=parents, tries=0, text=text); c.save()
    return dict(action="generate", it=s["it"], kind=kind, text=text, tried=tried(c), stall=s.get("stall", 0) >= 2)

def submit(c, f, rvf=None):
    s = c.s; N = "_n" in c.m; rv = json.load(open(rvf)) if rvf else None; o = json.load(open(f)); pend = s["pend"]
    code = re.sub(r"^```\w*\n|\n```\s*$", "", o["code"].strip()); it = s["it"]
    src = f"{c.dir}/code/{it:03d}_{pend['tries']}.cc"; open(src, "w").write(code)
    exe = f"/tmp/{os.path.basename(c.dir)}_{it}"
    ok, err = build(src, exe)
    if not ok and pend["tries"] < RMAX:
        pend["tries"] += 1; c.save()
        return dict(action="repair", it=it, text=CONTRACT + "\n\nThe following code failed to compile. FIX COMPILATION ONLY. "
                    "Do not redesign. Do not rename.\n\nCODE\n```cpp\n" + code + "\n```\n\nCOMPILER DIAGNOSTIC\n" + err)
    met, err2 = (simulate(exe) if ok else (None, err))
    if os.path.exists(exe): os.remove(exe)
    import urllib.request
    emb, sim = json.load(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:8765",
        json.dumps(dict(name=o["name"], description=o["description"], code=code)).encode()), timeout=300))
    ref = lru_ref()
    rec = dict(it=it, kind=pend["kind"], parents=pend["parents"], tries=pend["tries"], compiled=ok, name=o["name"],
               desc=o["description"], sha=hashlib.sha256(code.encode()).hexdigest()[:12], src=src, **sim,
               **(met or dict(ipc=None, hr=None, load_hr=None)), error=None if met else err2[:300])
    nxt = "next"; extra = {}
    if met:
        comp = 0.5 * (met["ipc"] / ref["ipc"] + met["hr"] / ref["hr"]) - 1; rec["reward"] = comp
        fit = fitness(met["ipc"], ref["ipc"], rv) if N else comp; rec["fit"] = fit; rec["rv_loop"] = rv; rec["card"] = o.get("card")
        prev = c.get(pend["parents"][0]) if pend["parents"] else None
        a = dict(it=it, name=o["name"], desc=o["description"], code=code, emb=[float(x) for x in emb], reward=fit, fit=fit, rv=rv, **met)
        s["archive"].append(a)
        gain = max(0, fit - s["best"]) if s["best"] > -9 else 0
        s["b"] = s["b"] + 2 if gain > EPS else s["b"] - 1
        s["stall"] = 0 if (gain > EPS or o.get("card")) else s.get("stall", 0) + 1   # *_n3: two steps without gain -> new idea
        if fit > s["best"]: s["best"] = fit
        if c.m.split("_n")[0] == "mosaic":
            par = c.get(s["parent"]) if s["parent"] is not None else None
            if pend["kind"] == "crossover": s["parent"] = it; s["grace"] = 3       # new lineage root, 3 redesign steps
            elif par is None or fit > par["reward"]: s["parent"] = it
            elif s["grace"] > 0:
                s["grace"] -= 1
                if s["grace"] == 0: s["parent"] = max(s["archive"], key=lambda a: a["reward"])["it"]
            nxt = "memory"
            extra["text"] = ("A new cache policy was simulated.\n\n" + (f"PARENT {prev['name']}: {prev['desc']} IPC {prev['ipc']:.4f}, hit rate {prev['hr']:.2f}%\n" if prev else
                f"REFERENCE LRU: IPC {ref['ipc']:.4f}, hit rate {ref['hr']:.2f}%\n") +
                f"CHILD {o['name']}: {o['description']} IPC {met['ipc']:.4f}, hit rate {met['hr']:.2f}%\n\n" + mem_block(s["mem"]))
            if N: extra["text"] += "\n\n" + review_note(a) + "\nRecord lessons about which ideas reviewers already know and which directions are still open."
            s["memreq"] = extra["text"]
    elif c.m.split("_n")[0] == "mosaic": s["b"] -= 1
    s["it"] += 1; s["pend"] = None; c.save()
    open(c.dir + "/log.jsonl", "a").write(json.dumps(rec) + "\n")
    return dict(action=nxt, it=it, ipc=rec["ipc"], sp=round(rec["sim_paper"], 3), sf=round(rec["sim_full"], 3), kind=rec["kind"], **extra)

def memory(c, f):
    o = json.load(open(f))
    for k in FIELDS:
        for x in o.get(k, []): c.s["mem"][k].append(x[:240])
        c.s["mem"][k] = c.s["mem"][k][-8:]
    c.s["memreq"] = None; c.save(); return dict(action="next")

if __name__ == "__main__":
    if sys.argv[1] == "init": print(json.dumps(lru_ref())); print(open("runs/baselines_replay.json").read()); sys.exit()
    c = Chain(sys.argv[2], sys.argv[3])
    if sys.argv[1] == "propose":
        print(json.dumps(propose(c)))
    else: print(json.dumps({"submit": submit, "memory": memory}[sys.argv[1]](c, *sys.argv[4:])))
