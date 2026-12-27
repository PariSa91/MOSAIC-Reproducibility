"""MOSAIC V3 controller (method mosaic_v3), built on ctl_multi.py; other methods behave exactly as in ctl_multi.py.
   Extra command: ctl_v3.py select <method> <rep>  -> final policy by the pre-fixed rule.
Search controllers for the Figure 2 reproduction. State lives in runs/<chain>/.
   ctl.py propose <method> <rep>          -> JSON LLM request for the next iteration
   ctl.py submit  <method> <rep> <file>   -> compile, simulate, log; returns next action
   ctl.py memory  <method> <rep> <file>   -> apply the distilled lessons
Methods: replay (AlphaEvolve-adapted), topk (FunSearch-adapted), got (Graph-of-Thought), mosaic.
"""
import sys, os, json, re, subprocess, fcntl, time, hashlib, contextlib

HERE = os.path.dirname(os.path.abspath(__file__)); os.chdir(HERE)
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
    r = subprocess.run(["g++", "-O2", "--std=c++11", "-w", "-I", "inc", "-o", exe, src, "harness_strict.cc"],
                       capture_output=True, text=True)
    return r.returncode == 0, r.stderr[:3000]

TRAIN = os.environ["TRAIN"]
SUFFIX = os.environ["SUFFIX"]
assert re.fullmatch(r"[A-Za-z0-9_.-]+", SUFFIX)
STREAMS = [(k, int(v)) for k, v in (t.rsplit(":",1) for t in TRAIN.split(","))]
for path,skip in STREAMS:
    if not (0 <= skip < os.path.getsize(path)//24 and os.path.getsize(path)%24 == 0):
        raise ValueError("invalid stream or skip: "+path)

def simulate(exe):
    rows = []
    for path,skip in STREAMS:
        row = dict(path=path,skip=skip,hr=None,load_hr=None)
        rows.append(row)
        try:
            r = subprocess.run([exe,path,"/dev/null",str(skip)], capture_output=True,text=True,errors="replace",timeout=60)
        except subprocess.TimeoutExpired:
            row["error"]="timeout"; continue
        m = re.search(r"REPLAY (\d+) (\d+) (\d+) (\d+)\s*\Z",r.stdout)
        if r.returncode or not m:
            row["error"]=f"invalid replay (exit {r.returncode})"; continue
        ta,th,da,dh = map(int,m.groups())
        if ta!=os.path.getsize(path)//24-skip or not 0<da<=ta or th>ta or dh>da:
            row["error"]="bad replay counts"; continue
        row.update(ta=ta,th=th,da=da,dh=dh,hr=100*th/ta,load_hr=100*dh/da)
    return rows

def aggregate(rows, refrows):
    for a,b in zip(rows,refrows):
        a.update(lru_hr=b["hr"],lru_load_hr=b["load_hr"],delta=None if a["hr"] is None else a["hr"]-b["hr"])
    if any("error" in r for r in rows): return None
    def avg(key): return sum(r[key] for r in rows)/len(rows)
    return dict(hr=avg("hr"),load_hr=avg("load_hr"),reward=avg("delta"),streams=rows)

def lru_ref():
    import tempfile
    key=hashlib.sha256((TRAIN+repr([(os.stat(p).st_size,os.stat(p).st_mtime_ns) for p,_ in STREAMS]+[(os.stat(p).st_size,os.stat(p).st_mtime_ns) for p in ["baselines/lru.cc","harness_strict.cc"]])).encode()).hexdigest()[:16]
    os.makedirs("runs",exist_ok=True)
    name=f"runs/lru_{key}.json"
    with open(name+".lock","w") as lock:
        fcntl.flock(lock,fcntl.LOCK_EX)
        if not os.path.exists(name):
            with tempfile.TemporaryDirectory() as tmp:
                ok,err=build("baselines/lru.cc",tmp+"/lru")
                if not ok: raise RuntimeError(err)
                rows=simulate(tmp+"/lru")
                ref=aggregate(rows,rows)
                if not ref: raise RuntimeError(str(rows))
                json.dump(ref,open(name+".tmp","w")); os.replace(name+".tmp",name)
        return json.load(open(name))

def scores(a):
    details="; ".join(f"{os.path.basename(r['path'])}: total {r['hr']:.3f}% (LRU {r['lru_hr']:.3f}%), demand {r['load_hr']:.3f}%" for r in a["streams"])
    return f"mean total hit rate {a['hr']:.3f}%, mean gain vs LRU {a['reward']:+.3f} points | {details}"

class Chain:
    def __init__(s, m, rep):
        s.m, s.dir = m, f"runs/{m}_r{rep}_{SUFFIX}"; os.makedirs(s.dir + "/code", exist_ok=True)
        s.p = s.dir + "/state.json"
        s.s = json.load(open(s.p)) if os.path.exists(s.p) else dict(
            it=0, archive=[], mem={f: [] for f in FIELDS}, b=B0, parent=None, pend=None, grace=0, branch=0, best=-1e9,train=TRAIN)
        if s.s["train"]!=TRAIN: raise ValueError("TRAIN changed")
    def save(s):
        t = s.p + ".tmp"; json.dump(s.s, open(t, "w")); os.replace(t, s.p)
    def top(s, k): return sorted(s.s["archive"], key=lambda a: -(a["fit"] if "_n" in s.m else a["reward"]))[:k]
    def get(s, i): return next(a for a in s.s["archive"] if a["it"] == i)

def show(a, tag):
    return (f"{tag}: {a['name']} | {scores(a)}\nDescription: {a['desc']}\n```cpp\n{a['code']}\n```")

def mem_block(mem):
    t = {"PRINCIPLES": "Principles learned so far", "DONTS": "Don'ts", "KNOBS": "Knobs tried", "OPEN_Q": "Open questions"}
    return "LONG-TERM MEMORY\n" + "\n".join(f"{t[f]}:\n" + ("\n".join("  - " + x for x in mem[f]) or "  (empty)") for f in FIELDS)

def novelty(mem):
    tried = "; ".join(mem["KNOBS"]) or "none recorded"; oq = "; ".join(mem["OPEN_Q"]) or "none recorded"
    return (f"NOVELTY: mechanism families already tried: {tried}. Untested directions: {oq}. "
            "Identify which mechanism families have been tried and propose a candidate that is structurally distinct: "
            "change the state organisation or the signal source, not only parameters.")

GOAL = "GOAL: maximize the unweighted mean over training streams of total LLC hit rate minus LRU total hit rate, in percentage points. Demand hit rate is diagnostic only."
START = "There is no evaluated policy yet. Design a first replacement policy that should beat LRU."

def fitness(reward, rv):
    """Objective of the *_n variants: performance + (1 - overlap with nearest prior idea) + reviewer novelty."""
    p = max(-1, min(1, reward / 3))
    return p + (1 - float(rv["overlap_nearest"])) + (float(rv["novelty"]) - 1) / 4

def review_note(a):
    v = a["rv"]
    return (f"PROGRAM COMMITTEE REVIEW of {a['name']}: novelty {float(v['novelty']):.1f}/5, idea overlap with nearest prior work "
            f"{float(v['overlap_nearest']):.2f}. Mechanism as read from the code: {v['mechanism']} Nearest prior work: {v['nearest_prior']} "
            f"Real difference: {v['delta']}")

NGOAL = ("\n\nOBJECTIVE: the score is mean total hit rate gain plus the novelty of the IDEA as an ISCA/HPCA/MICRO reviewer would judge it. Renaming, retuning, "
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
        body = START if not ps else ("The best evaluated policies so far, highest mean total hit rate gain first:\n\n" +
            "\n\n".join(show(a, f"Policy {i+1}") for i, a in enumerate(ps)) + "\n\nWrite an improved policy with higher mean total hit rate gain.")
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
            a = max(br, key=lambda a: a["reward"])
            body = show(a, "Current node") + "\n\nEXPLOIT: refine this node into a policy with higher mean total hit rate gain."
            kind = "exploit"; parents = [a["it"]]
    else:
        mem = s["mem"]
        if not s["archive"]:
            body = mem_block(mem) + "\n\n" + START; kind = "start"
        elif s["b"] <= 0 and len(s["archive"]) >= 2:
            pool = c.top(TOPM); A = pool[0]
            B = (max(pool[1:], key=lambda p: float(p["rv"]["novelty"]) - float(p["rv"]["overlap_nearest"])) if N else
                 pool[1])
            body = (mem_block(mem) + "\n\n" + novelty(mem) + "\n\n" + show(A, "PARENT A") + "\n\n" + show(B, "PARENT B") +
                    "\n\nTASK: CROSSOVER. Merge complementary mechanisms. The child must keep identifiable building blocks from both parents.")
            kind = "crossover"; parents = [A["it"], B["it"]]; s["b"] = B0
        else:
            P = c.get(s["parent"])
            body = (mem_block(mem) + "\n\n" + novelty(mem) + "\n\n" + show(P, "PARENT POLICY") +
                    "\n\nTASK: REFINE the parent policy, addressing one or two weaknesses.")
            kind = "exploit"; parents = [P["it"]]
    if N: body += "".join("\n\n" + review_note(c.get(i)) for i in parents) + NGOAL
    text = "\n\n".join([CONTRACT, exemplar(), GOAL + "\nREFERENCE LRU: " + scores(lru_ref()), body])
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
    ref = lru_ref()
    rows = simulate(exe) if ok else []
    met = aggregate(rows,ref["streams"]) if ok else None
    err2 = "; ".join(r["path"]+": "+r["error"] for r in rows if "error" in r) if ok else err
    if os.path.exists(exe): os.remove(exe)
    rec = dict(it=it, kind=pend["kind"], parents=pend["parents"], tries=pend["tries"], compiled=ok, name=o["name"],
               desc=o["description"], sha=hashlib.sha256(code.encode()).hexdigest()[:12], src=src,
               **(met or dict(reward=None, hr=None, load_hr=None,streams=rows)), error=None if met else err2[:300])
    nxt = "next"; extra = {}
    if met:
        fit = fitness(met["reward"], rv) if N else met["reward"]; rec["fit"] = fit; rec["rv_loop"] = rv; rec["card"] = o.get("card")
        prev = c.get(pend["parents"][0]) if pend["parents"] else None
        a = dict(it=it, name=o["name"], desc=o["description"], code=code, fit=fit, rv=rv, **met)
        s["archive"].append(a)
        gain = max(0, fit - s["best"]) if s["archive"][:-1] else 0
        s["b"] = s["b"] + 2 if gain > EPS else s["b"] - 1
        s["stall"] = 0 if (gain > EPS or o.get("card")) else s.get("stall", 0) + 1   # *_n3: two steps without gain -> new idea
        if fit > s["best"]: s["best"] = fit
        if c.m.split("_n")[0] == "mosaic":
            par = c.get(s["parent"]) if s["parent"] is not None else None
            if pend["kind"] == "crossover": s["parent"] = it; s["grace"] = 3       # new lineage root, 3 redesign steps
            elif par is None or fit > par["fit"]: s["parent"] = it
            elif s["grace"] > 0:
                s["grace"] -= 1
                if s["grace"] == 0: s["parent"] = max(s["archive"], key=lambda a: a["fit"])["it"]
            nxt = "memory"
            extra["text"] = ("A new cache policy was simulated.\n\n" + (f"PARENT {prev['name']}: {prev['desc']} {scores(prev)}\n" if prev else
                f"REFERENCE LRU: {scores(ref)}\n") +
                f"CHILD {o['name']}: {o['description']} {scores(met)}\n\n" + mem_block(s["mem"]))
            if N: extra["text"] += "\n\n" + review_note(a) + "\nRecord lessons about which ideas reviewers already know and which directions are still open."
            s["memreq"] = extra["text"]
    elif c.m.split("_n")[0] == "mosaic": s["b"] -= 1
    s["it"] += 1; s["pend"] = None; c.save()
    open(c.dir + "/log.jsonl", "a").write(json.dumps(rec) + "\n")
    return dict(action=nxt, it=it, reward=rec["reward"], kind=rec["kind"], **extra)

def memory(c, f):
    o = json.load(open(f))
    for k in FIELDS:
        for x in o.get(k, []): c.s["mem"][k].append(x[:240])
        c.s["mem"][k] = c.s["mem"][k][-8:]
    c.s["memreq"] = None; c.save(); return dict(action="next")


# ============================ MOSAIC V3 (method name v3_n3) ============================
# V3 = V2 (idea stage + blind reviewer novelty in the fitness, run by loop_v3.js) plus generalization-aware performance search:
#  (a) robust fitness: every training stream is split into KPH disjoint phases; R = mean phase gain - LAM * max(0, -worst phase gain)
#  (b) guarded deployment: each policy is wrapped in set dueling against LRU (v3/guard_*.h); the guarded file is the deployed policy
#  (c) verifier feedback: demand vs writeback hits vs LRU, gap to the Belady bound, per-phase gains, where the policy loses
#  (d) knob tuning by cheap replays (no LLM calls) when a proposal sets a new chain best raw R; evaluations are counted
#  (e) final selection by the guarded robust score among policies with in-loop idea overlap <= OVL_MAX (rule fixed before runs)
KPH, LAM, PSCALE, OVL_MAX, TUNE_MAX, INERT = 4, 0.5, 1.5, 0.5, 20, 0.10
V3 = lambda c: c.m.split("_n")[0] == "v3"

def build_v3(src, exe):
    r = subprocess.run(["g++", "-O2", "--std=c++11", "-w", "-I", "inc", "-o", exe, src, "v3/harness_v3.cc"], capture_output=True, text=True)
    return r.returncode == 0, r.stderr[:3000]

def guard_src(code):
    return open("v3/guard_head.h").read() + code + "\n" + open("v3/guard_tail.h").read()

def phases(exe):
    """Replay every training stream; returns list of dict(ta,th,da,dh,ph=[[ta,th,da,dh]*KPH]) or None on any failure."""
    out = []
    for path, skip in STREAMS:
        try: r = subprocess.run([exe, path, str(skip), str(KPH)], capture_output=True, text=True, errors="replace", timeout=90)
        except subprocess.TimeoutExpired: return None, "timeout"
        m = re.search(r"REPLAY (\d+) (\d+) (\d+) (\d+)", r.stdout)
        if r.returncode or not m: return None, ("writeback bypass (forbidden)" if "WBBYPASS" in r.stdout else f"invalid replay (exit {r.returncode})")
        ph = [list(map(int, x)) for x in re.findall(r"PHASE \d+ (\d+) (\d+) (\d+) (\d+)", r.stdout)]
        dv = re.search(r"DIV (\d+) (\d+) (\d+)", r.stdout)
        out.append(dict(path=path, skip=skip, c=list(map(int, m.groups())), ph=ph, div=[int(dv[1]), int(dv[2]), int(dv[3])] if dv else [0, 0, 0]))
    return out, ""

def cached(name, fn):
    key = hashlib.sha256((TRAIN + name + repr([(os.stat(p).st_size, os.stat(p).st_mtime_ns) for p, _ in STREAMS]) + str(KPH)).encode()).hexdigest()[:16]
    f = f"runs/v3ref_{key}.json"
    with open(f + ".lock", "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if not os.path.exists(f): json.dump(fn(), open(f + ".tmp", "w")); os.replace(f + ".tmp", f)
    return json.load(open(f))

def refs():
    def mk(n):
        def g():
            e = f"/tmp/v3ref_{n}_{os.getpid()}"; ok, err = build_v3(f"baselines/{n}.cc", e); assert ok, err
            r, err = phases(e); os.remove(e); assert r, err; return r
        return g
    def opt():
        e = "/tmp/v3opt_%d" % os.getpid(); subprocess.run(["g++", "-O2", "-o", e, "v3/opt_phase.cc"], check=True); out = []
        for path, skip in STREAMS:
            o = subprocess.run([e, path, str(skip), str(KPH)], capture_output=True, text=True).stdout
            m = re.search(r"REPLAY (\d+) (\d+) (\d+) (\d+)", o)
            out.append(dict(path=path, c=list(map(int, m.groups())), ph=[list(map(int, x)) for x in re.findall(r"PHASE \d+ (\d+) (\d+) (\d+) (\d+)", o)]))
        os.remove(e); return out
    def prof():
        e = "/tmp/v3prof_%d" % os.getpid(); subprocess.run(["g++", "-O2", "-o", e, "v3/profile.cc"], check=True); out = []
        for path, skip in STREAMS:
            o = subprocess.run([e, path, str(skip)], capture_output=True, text=True).stdout.split("\n")
            out.append(dict(dem=list(map(int, o[0].split()[1:])), wb=list(map(int, o[1].split()[1:]))))
        os.remove(e); return out
    return dict(lru=cached("lru", mk("lru")), shippp=cached("shippp", mk("shippp")), opt=cached("opt", opt), prof=cached("prof", prof))

def score(rows, R):
    """Per-stream and per-phase total-hit-rate gains vs LRU (points) and the robust score."""
    L = R["lru"]; st = []; allph = []
    for a, l, o in zip(rows, L, R["opt"]):
        g = 100 * (a["c"][1] - l["c"][1]) / a["c"][0]
        pg = [100 * (x[1] - y[1]) / x[0] for x, y in zip(a["ph"], l["ph"])]; allph += pg
        wb_l = l["c"][1] - l["c"][3]; wb = a["c"][1] - a["c"][3]
        st.append(dict(w=os.path.basename(a["path"]), hr=100 * a["c"][1] / a["c"][0], gain=g, load_hr=100 * a["c"][3] / a["c"][2],
                       dem=a["c"][3] - l["c"][3], wb=wb - wb_l, gapcap=(a["c"][1] - l["c"][1]) / max(1, o["c"][1] - l["c"][1]),
                       ph=pg, div=a["div"][1] / max(1, a["div"][0]), young=a["div"][2] / max(1, a["div"][0]), bound=100 * (o["c"][1] - l["c"][1]) / a["c"][0]))
    mean = sum(x["gain"] for x in st) / len(st)
    rob = sum(allph) / len(allph) - LAM * max(0.0, -min(allph))
    ne = sum(a.get("div", [0, 0])[0] for a in rows); nd = sum(a.get("div", [0, 0])[1] for a in rows)
    return dict(gain=mean, R=rob, worst=min(allph), streams=st, div=nd / max(1, ne), inert=nd < INERT * ne)

def diag(sc, tag="raw policy"):
    return ((f"{tag}: INERT (its victim equals LRU's choice in over {100-100*INERT:.0f}% of evictions; scored as a loss). " if sc.get("inert") else "") + f"{tag}: robust score {sc['R']:+.3f} (mean gain {sc['gain']:+.3f} points, worst phase {sc['worst']:+.3f}) | " +
            "; ".join(f"{x['w']}: total {x['hr']:.2f}% ({x['gain']:+.2f} vs LRU, Belady bound {x['bound']:+.2f}, captures {100*x['gapcap']:.0f}% of the LRU-to-Belady gap), "
                      f"victim differs from LRU's choice in {100*x['div']:.1f}% of evictions and is one of the 8 most recently used lines of its set in {100*x['young']:.1f}% of evictions, demand hits {x['dem']:+d} and writeback hits {x['wb']:+d} vs LRU, phase gains [" + ", ".join(f"{p:+.2f}" for p in x["ph"]) + "]"
                      for x in sc["streams"]))

def facts(R):
    t = []
    for l, o, s, p in zip(R["lru"], R["opt"], R["shippp"], R["prof"]):
        w = os.path.basename(l["path"]); wa = l["c"][0] - l["c"][2]
        t.append(f"{w}: LRU total hit rate {100*l['c'][1]/l['c'][0]:.2f}%, demand {100*l['c'][3]/l['c'][2]:.2f}%, LRU hits {100*(l['c'][1]-l['c'][3])/max(1,wa):.1f}% of writebacks. "
                 f"Belady bound total {100*o['c'][1]/o['c'][0]:.2f}%, demand {100*o['c'][3]/o['c'][2]:.2f}%. SHiP++ total {100*s['c'][1]/s['c'][0]:.2f}% "
                 f"(demand hits {s['c'][3]-l['c'][3]:+d}, writeback hits {(s['c'][1]-s['c'][3])-(l['c'][1]-l['c'][3]):+d} vs LRU). "
                 f"LRU stack profile: {100*sum(p['wb'][:8])/max(1,sum(p['wb'][:16])):.2f}% of writeback hits find their line among the 8 most recently used lines of its set "
                 f"({100*sum(p['wb'][:4])/max(1,sum(p['wb'][:16])):.1f}% among the 4 most recent); demand hits are spread over all 16 positions "
                 f"({100*sum(p['dem'][8:16])/max(1,sum(p['dem'][:16])):.1f}% at positions 8-15) and {100*p['dem'][16]/max(1,sum(p['dem'])):.1f}% of demand accesses miss under LRU.")
    return ("VERIFIER FACTS (training streams):\n" + "\n".join(t) +
            "\nThe score is TOTAL hit rate (demand plus writeback). A writeback that finds its line evicted is a miss: evicting a line while it is still "
            "dirty in the upper levels loses its writeback hit. The score is robust: the measured window is cut into "
            f"{KPH} disjoint phases and the score is the mean phase gain minus {LAM} times the loss in the worst phase, so a policy must not lose to LRU in any phase.\n"
            "DEPLOYMENT: your policy is automatically wrapped in a set-dueling guard against LRU; do not implement LRU fallback or set dueling yourself. "
            "The robust score of your own mechanism (unguarded) drives the search. A mechanism that picks the same victim as LRU in more than "
            f"{100-100*INERT:.0f}% of evictions is INERT and gets the lowest possible score: the policy must change decisions and win hits, not imitate LRU or gate its own mechanism off.")

def fitness_v3(sc, rv):
    """Performance term from the unguarded robust score; an inert mechanism (same victim as LRU in over 90% of evictions) gets the floor -6."""
    p = -6.0 if sc.get("inert") else max(-6, min(6, sc["R"] / PSCALE))
    return p + (1 - float(rv["overlap_nearest"])) + (float(rv["novelty"]) - 1) / 4

def eval_code(code, tag):
    """Builds and replays raw and guarded versions. Returns (raw_score, guarded_score, guarded_ok, err, n_evals)."""
    R = refs(); e = f"/tmp/v3_{tag}_{os.getpid()}"; src = e + ".cc"; open(src, "w").write(code)
    ok, err = build_v3(src, e)
    if not ok: return None, None, False, err, 0
    rows, err = phases(e); os.remove(e)
    if not rows: return None, None, False, err, 1
    open(src, "w").write(guard_src(code)); gok, gerr = build_v3(src, e); grows = None
    if gok: grows, _ = phases(e); os.remove(e)
    return score(rows, R), (score(grows, R) if grows else None), bool(grows), "", 2

KNOB = re.compile(r"^(\s*#define\s+([A-Za-z_]\w*)\s+\(?)(\d+)(u|U)?(\)?\s*(//.*)?)$|^(\s*(?:static\s+)?(?:const|constexpr)\s+(?:unsigned\s+|signed\s+)?[\w:]+\s+([A-Za-z_]\w*)\s*=\s*)(\d+)(u|U)?(\s*;.*)$", re.M)
SKIP = re.compile(r"SET|WAY|CORE|ASSOC|BLOCK|LINE_SIZE|NUM_CPUS|CPU", re.I)

def knobs(code):
    out = []
    for m in KNOB.finditer(code):
        name = m.group(2) or m.group(8); val = int(m.group(3) or m.group(9))
        if SKIP.search(name) or val == 0 or val > 1 << 20: continue
        out.append((name, val))
    return out[:8]

def setknob(code, name, val):
    def rep(m):
        if (m.group(2) or m.group(8)) != name: return m.group(0)
        return (m.group(1) + str(val) + (m.group(4) or "") + m.group(5)) if m.group(2) else (m.group(7) + str(val) + (m.group(10) or "") + m.group(11))
    return KNOB.sub(rep, code)

def tune(code, base_raw, tag):
    """Greedy one-pass coordinate search over integer knobs (halve / double / +-1 for small values); accepts a change if raw R rises
       by more than 0.03 points. Only training streams; no LLM call. Returns (code, raw, guarded, n_evals, changes)."""
    best, bR, n, ch = code, base_raw, 0, []
    for name, _ in knobs(code):
        cur = dict(knobs(best)).get(name)
        if cur is None: continue
        cands = sorted({v for v in [cur // 2, cur * 2] + ([cur - 1, cur + 1] if cur <= 4 else []) if v >= 1 and v != cur})
        for v in cands:
            if n >= TUNE_MAX: break
            trial = setknob(best, name, v)
            if trial == best: continue
            R = refs(); e = f"/tmp/v3t_{tag}_{os.getpid()}"; src = e + ".cc"; open(src, "w").write(trial)
            ok, _ = build_v3(src, e); n += 1
            if not ok: continue
            rows, _ = phases(e); os.remove(e)
            if not rows: continue
            sc = score(rows, R)
            if sc["R"] > bR["R"] + 0.03: best, bR = trial, sc; ch.append(f"{name}={v}")
    if best is code: return None, None, None, n, ch
    raw, g, gok, err, k = eval_code(best, tag + "g")
    return best, raw, g, n + k, ch

def show_v3(a, tag):
    return (f"{tag}: {a['name']}\n{diag(a['raw'], 'Unguarded mechanism')}\n" +
            (f"Deployed (guarded) mean gain {a['g']['gain']:+.3f} points\n" if a.get("g") else "") +
            f"Description: {a['desc']}\n```cpp\n{a['code']}\n```")

def propose_v3(c):
    s = c.s
    if s.get("memreq"): return dict(action="memory", it=s["it"] - 1, text=s["memreq"])
    if s["it"] >= ITERS: return dict(action="done")
    if s["pend"]: return dict(action="generate", it=s["it"], kind=s["pend"]["kind"], text=s["pend"]["text"], tried=tried(c), stall=s.get("stall", 0) >= 2)
    mem = s["mem"]; kind, parents = "start", []
    if not s["archive"]:
        body = mem_block(mem) + "\n\n" + START
    elif s["b"] <= 0 and len(s["archive"]) >= 2:
        pool = c.top(TOPM); A = pool[0]
        B = max([p for p in pool[1:] if p["rv"] is not A["rv"]] or pool[1:], key=lambda p: float(p["rv"]["novelty"]) - float(p["rv"]["overlap_nearest"]))
        body = (mem_block(mem) + "\n\n" + novelty(mem) + "\n\n" + show_v3(A, "PARENT A") + "\n\n" + show_v3(B, "PARENT B") +
                "\n\nTASK: CROSSOVER. Merge complementary mechanisms. The child must keep identifiable building blocks from both parents.")
        kind = "crossover"; parents = [A["it"], B["it"]]; s["b"] = B0
    else:
        P = c.get(s["parent"])
        body = (mem_block(mem) + "\n\n" + novelty(mem) + "\n\n" + show_v3(P, "PARENT POLICY") +
                "\n\nTASK: REFINE the parent policy, addressing one or two weaknesses. Use the verifier diagnostics: the phases where it loses to LRU, "
                "demand versus writeback hits, and the remaining gap to the Belady bound.")
        kind = "exploit"; parents = [P["it"]]
    body += "".join("\n\n" + review_note(c.get(i)) for i in parents) + NGOAL.replace("mean total hit rate gain", "the robust total hit rate score")
    text = "\n\n".join([CONTRACT, exemplar(), GOAL.replace("GOAL: maximize", "GOAL: maximize the robust version of") + "\n\n" + facts(refs()), body])
    s["pend"] = dict(kind=kind, parents=parents, tries=0, text=text); c.save()
    return dict(action="generate", it=s["it"], kind=kind, text=text, tried=tried(c), stall=s.get("stall", 0) >= 2)

def submit_v3(c, f, rvf=None):
    s = c.s; rv = json.load(open(rvf)) if rvf else None; o = json.load(open(f)); pend = s["pend"]
    code = re.sub(r"^```\w*\n|\n```\s*$", "", o["code"].strip()); it = s["it"]
    src = f"{c.dir}/code/{it:03d}_{pend['tries']}.cc"; open(src, "w").write(code)
    exe = f"/tmp/{os.path.basename(c.dir)}_{it}"
    ok, err = build(src, exe)
    if not ok and pend["tries"] < RMAX:
        pend["tries"] += 1; c.save()
        return dict(action="repair", it=it, text=CONTRACT + "\n\nThe following code failed to compile. FIX COMPILATION ONLY. "
                    "Do not redesign. Do not rename.\n\nCODE\n```cpp\n" + code + "\n```\n\nCOMPILER DIAGNOSTIC\n" + err)
    if os.path.exists(exe): os.remove(exe)
    raw, g, gok, err2, nev = eval_code(code, f"{os.path.basename(c.dir)}_{it}") if ok else (None, None, False, err, 0)
    gsrc = None
    if gok: gsrc = f"{c.dir}/code/{it:03d}_{pend['tries']}_g.cc"; open(gsrc, "w").write(guard_src(code))
    rec = dict(it=it, kind=pend["kind"], parents=pend["parents"], tries=pend["tries"], compiled=ok, name=o["name"], desc=o["description"],
               sha=hashlib.sha256(code.encode()).hexdigest()[:12], src=src, gsrc=gsrc, sim_evals=nev,
               reward=(g or raw or {}).get("gain"), raw_reward=raw and raw["gain"], R_raw=raw and raw["R"], R_g=g and g["R"],
               hr=raw and sum(x["hr"] for x in raw["streams"]) / len(raw["streams"]),
               load_hr=raw and sum(x["load_hr"] for x in raw["streams"]) / len(raw["streams"]),
               g_hr=g and sum(x["hr"] for x in g["streams"]) / len(g["streams"]),
               g_load_hr=g and sum(x["load_hr"] for x in g["streams"]) / len(g["streams"]),
               raw=raw, g=g, error=None if raw else str(err2)[:300], rv_loop=rv, card=o.get("card"))
    logs = [rec]; nxt = "next"; extra = {}
    if raw:
        fit = fitness_v3(raw, rv); rec["fit"] = fit
        prevbest = max([a["raw"]["R"] for a in s["archive"]] or [-1e9])
        a = dict(it=it, name=o["name"], desc=o["description"], code=code, fit=fit, rv=rv, raw=raw, g=g, src=src, gsrc=gsrc)
        s["archive"].append(a)
        if raw["R"] > prevbest and not raw.get("inert"):          # (d) knob tuning of a new chain-best mechanism
            tc, traw, tg, n, ch = tune(code, raw, f"{os.path.basename(c.dir)}_{it}")
            rec["tune_evals"] = n
            if tc:
                tsrc = f"{c.dir}/code/{it:03d}_t.cc"; open(tsrc, "w").write(tc); tg_src = None
                if tg: tg_src = f"{c.dir}/code/{it:03d}_t_g.cc"; open(tg_src, "w").write(guard_src(tc))
                tfit = fitness_v3(traw, rv)
                s["archive"].append(dict(it=1000 + it, name=o["name"] + " (tuned)", desc=o["description"] + " Knobs tuned: " + ", ".join(ch),
                                         code=tc, fit=tfit, rv=rv, raw=traw, g=tg, src=tsrc, gsrc=tg_src, tuned_from=it))
                logs.append(dict(it=1000 + it, kind="tuned", tuned_from=it, changes=ch, src=tsrc, gsrc=tg_src, compiled=True, name=o["name"] + " (tuned)",
                                 reward=(tg or traw)["gain"], raw_reward=traw["gain"], R_raw=traw["R"], R_g=tg and tg["R"], raw=traw, g=tg, fit=tfit, rv_loop=rv))
                fit = max(fit, tfit)
        gain = max(0, fit - s["best"]) if s["archive"][:-1] else 0
        s["b"] = s["b"] + 2 if gain > EPS else s["b"] - 1
        s["stall"] = 0 if (gain > EPS or o.get("card")) else s.get("stall", 0) + 1
        if fit > s["best"]: s["best"] = fit
        par = c.get(s["parent"]) if s["parent"] is not None else None
        me = max([x for x in s["archive"] if x["it"] in (it, 1000 + it)], key=lambda x: x["fit"])["it"]
        if pend["kind"] == "crossover": s["parent"] = me; s["grace"] = 3
        elif par is None or fit > par["fit"]: s["parent"] = me
        elif s["grace"] > 0:
            s["grace"] -= 1
            if s["grace"] == 0: s["parent"] = max(s["archive"], key=lambda x: x["fit"])["it"]
        prev = c.get(pend["parents"][0]) if pend["parents"] else None
        nxt = "memory"
        extra["text"] = ("A new cache policy was simulated.\n\n" + (f"PARENT {prev['name']}: {prev['desc']}\n{diag(prev['raw'])}\n" if prev else "") +
                         f"CHILD {o['name']}: {o['description']}\n{diag(raw)}\n" + (f"Knob tuning found: {', '.join(logs[-1]['changes'])} -> robust score {logs[-1]['R_raw']:+.3f}\n" if len(logs) > 1 else "") +
                         "\n" + mem_block(s["mem"]) + "\n\n" + review_note(a) +
                         "\nRecord lessons about which mechanisms lose or win hits in which phases, demand versus writeback hits, which ideas reviewers already know and which directions are still open.")
        s["memreq"] = extra["text"]
    else: s["b"] -= 1
    s["it"] += 1; s["pend"] = None; c.save()
    with open(c.dir + "/log.jsonl", "a") as fh:
        for r in logs: fh.write(json.dumps(r) + "\n")
    return dict(action=nxt, it=it, reward=rec["reward"], R_raw=rec["R_raw"], R_g=rec["R_g"], kind=rec["kind"], **extra)

def select_v3(c):
    """Pre-fixed rule: among archived policies (proposals and tuned variants) whose in-loop idea overlap is <= OVL_MAX,
       the highest guarded robust score on the training streams; if none qualifies, the highest guarded robust score overall."""
    A = [a for a in c.s["archive"] if a.get("g")]
    ok = [a for a in A if float(a["rv"]["overlap_nearest"]) <= OVL_MAX]
    b = max(ok or A, key=lambda a: a["g"]["R"])
    out = dict(chain=c.dir, it=b["it"], name=b["name"], src=b["src"], gsrc=b["gsrc"], R_g=b["g"]["R"], gain_g=b["g"]["gain"], R_raw=b["raw"]["R"],
               gain_raw=b["raw"]["gain"], overlap_loop=float(b["rv"]["overlap_nearest"]), qualified=bool(ok), rule="max guarded robust score, overlap<=%.2f" % OVL_MAX)
    json.dump(out, open(c.dir + "/selected.json", "w"), indent=1); return out

if __name__ == "__main__":
    if sys.argv[1] == "init": print(json.dumps(lru_ref())); print(json.dumps(refs())[:300]); sys.exit()
    c = Chain(sys.argv[2], sys.argv[3]); v = V3(c)
    if sys.argv[1] == "propose": print(json.dumps(propose_v3(c) if v else propose(c)))
    elif sys.argv[1] == "select": print(json.dumps(select_v3(c)))
    else: print(json.dumps({"submit": submit_v3 if v else submit, "memory": memory}[sys.argv[1]](c, *sys.argv[4:])))
