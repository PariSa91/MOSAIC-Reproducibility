"""MOSAIC prefetcher port: base library = the V3 part of ctl_v3.py (and of ctl_v5base.py for V8) with only the task parts exchanged
(PROTOCOL_PREFETCH.md, lead's port rule). Exchanged: contract, exemplar, GOAL, START (from pfeval.py), evaluator (pfeval build/raw/derive
on the search window), performance metric per method (covgain for v3/v4, gain for v8), inert rule (metrics.inert), diagnostics, no guard.
Unchanged: phases KPH=4, LAM=0.5, PSCALE=1.5, OVL_MAX=0.5, TUNE_MAX=20, RMAX=4, B0=5, EPS, TOPM, memory fields, knob regex and tuning rule,
fitness formula, review note, novelty prompt, crossover/refine bookkeeping. See PORT_NOTES.md for every change.
Set METRIC before use: "covgain" (v3, v4) or "gain" (v8)."""
import os, sys, json, re, hashlib, contextlib
HERE = os.path.dirname(os.path.abspath(__file__)); os.chdir(HERE); sys.path.insert(0, HERE)
import pfeval as P

ITERS, RMAX = int(os.environ.get("ITERS", 25)), 4
B0, EPS, TOPM = 5, 1e-3, 8
FIELDS = ["PRINCIPLES", "DONTS", "KNOBS", "OPEN_Q"]
KPH, LAM, PSCALE, OVL_MAX, TUNE_MAX = 4, 0.5, 1.5, 0.5, 20
METRIC = "covgain"

CONTRACT = P.CONTRACT
def exemplar(): return P.exemplar()
GOAL = P.GOAL
START = P.START
LABEL = {"covgain": "coverage gain (L1D load misses removed, points of the no-prefetch misses, over IP-stride; a late prefetch counts as a miss)",
         "gain": "IPC gain (model IPC in % over IP-stride)"}

def build(src, exe): return P.build(src, exe)

class Chain:
    def __init__(s, m, rep):
        s.m, s.dir = m, f"runs/{m}_r{rep}"; os.makedirs(s.dir + "/code", exist_ok=True); os.makedirs(s.dir + "/calls", exist_ok=True)
        s.p = s.dir + "/state.json"
        s.s = json.load(open(s.p)) if os.path.exists(s.p) else dict(
            it=0, archive=[], mem={f: [] for f in FIELDS}, b=B0, parent=None, pend=None, grace=0, branch=0, best=-1e9, metric=METRIC)
        if s.s.get("metric") != METRIC: raise ValueError("metric changed")
    def save(s):
        t = s.p + ".tmp"; json.dump(s.s, open(t, "w")); os.replace(t, s.p)
    def top(s, k): return sorted(s.s["archive"], key=lambda a: -a["fit"])[:k]
    def get(s, i): return next(a for a in s.s["archive"] if a["it"] == i)

def mem_block(mem):
    t = {"PRINCIPLES": "Principles learned so far", "DONTS": "Don'ts", "KNOBS": "Knobs tried", "OPEN_Q": "Open questions"}
    return "LONG-TERM MEMORY\n" + "\n".join(f"{t[f]}:\n" + ("\n".join("  - " + x for x in mem[f]) or "  (empty)") for f in FIELDS)

def novelty(mem):
    tried = "; ".join(mem["KNOBS"]) or "none recorded"; oq = "; ".join(mem["OPEN_Q"]) or "none recorded"
    return (f"NOVELTY: mechanism families already tried: {tried}. Untested directions: {oq}. "
            "Identify which mechanism families have been tried and propose a candidate that is structurally distinct: "
            "change the state organisation or the signal source, not only parameters.")

def review_note(a):
    v = a["rv"]
    return (f"PROGRAM COMMITTEE REVIEW of {a['name']}: novelty {float(v['novelty']):.1f}/5, idea overlap with nearest prior work "
            f"{float(v['overlap_nearest']):.2f}. Mechanism as read from the code: {v['mechanism']} Nearest prior work: {v['nearest_prior']} "
            f"Real difference: {v['delta']}")

def ngoal():
    what = "robust coverage gain over IP-stride" if METRIC == "covgain" else "robust IPC gain over IP-stride"
    return ("\n\nOBJECTIVE: the score is the " + what + " plus the novelty of the IDEA as an ISCA/HPCA/MICRO reviewer would judge it. Renaming, retuning, "
            "resizing or combining known pieces scores as known. Use the reviews above: keep what earned novelty, and replace the part the reviewer "
            "found in prior work with a different principle, signal or objective that the code really implements and that affects decisions.")

def tried(c):
    return "\n".join(f"- novelty {float(a['rv']['novelty']):.1f}, overlap {float(a['rv']['overlap_nearest']):.2f} ({a['rv']['nearest_prior'][:60]}): {a['rv']['mechanism'][:260]}"
                     for a in c.s["archive"] if a.get("rv")) or "(none yet)"

def memory(c, f):
    o = json.load(open(f))
    for k in FIELDS:
        for x in o.get(k, []): c.s["mem"][k].append(x[:240])
        c.s["mem"][k] = c.s["mem"][k][-8:]
    c.s["memreq"] = None; c.save(); return dict(action="next")

# ---------------- evaluator (pfeval on the search window only) ----------------
def refs(): return P.refs()
calls = dict(passes=[], stream_attempts=0)

def run(exe, first=False):
    """Full window (first=False) or stage-1 phase 0 only (first=True: warm-up + the first quarter of the measured window,
       one phase; its counters equal phase 0 of the full run exactly, checked for ip_stride and next_line)."""
    import subprocess
    meas = P.MEAS // KPH if first else P.MEAS; nph = 1 if first else KPH
    calls["stream_attempts"] += 1
    try: r = subprocess.run([exe, P.STREAM, str(P.WARM), str(meas), str(nph)], capture_output=True, text=True, errors="replace", timeout=90)
    except subprocess.TimeoutExpired: return None, "prefetcher timed out (infinite loop or far too slow)"
    m = re.search(r"^PF (\d+) ([\d.]+) " + " ".join([r"(\d+)"] * 9), r.stdout, re.M)
    ph = re.findall(r"^PHASE \d+ (.*)$", r.stdout, re.M)
    if r.returncode or not m or len(ph) != nph: err = f"prefetcher crashed (exit {r.returncode})"; calls["passes"].append(dict(first=first, error=err)); return None, err
    tot = dict(zip(P.COLS, [float(m.group(2))] + [int(m.group(i)) for i in range(3, 12)]))
    calls["passes"].append(dict(first=first, error=None))
    return dict(tot=tot, ph=[dict(zip(P.COLS, map(float, p.split()))) for p in ph]), ""

def score(x, first=False):
    """Method score of one run: pfeval.derive metrics, per-phase metric values, robust R, inert."""
    R = refs()
    if first:   # stage-1 references: phase 0 of the full reference runs (identical counters)
        R = {k: (dict(tot=v["ph"][0], ph=v["ph"][:1]) if k != "window" else v) for k, v in R.items()}
        x = dict(tot=x["ph"][0], ph=x["ph"][:1])
    m = P.derive(x, R)
    if first: m["ipc"] = (P.MEAS // KPH) / x["tot"]["cycles"]
    phv = [p[METRIC] for p in m["ph"]]
    rob = sum(phv) / len(phv) - LAM * max(0.0, -min(phv))
    return dict(R=rob, gain=m[METRIC], worst=min(phv), phv=phv, inert=bool(m["inert"]), metrics=m, first=first)

def eval_code(code, tag):
    """Builds and runs the raw prefetcher on the full window. Returns (score, err, n_evals). No guard (port rule 5)."""
    e = f"/tmp/pf_{tag}_{os.getpid()}"; src = e + ".cc"; open(src, "w").write(code)
    ok, err = build(src, e)
    if not ok: return None, "compile: " + err, 0
    x, err = run(e); os.remove(e)
    return (score(x) if x else None), err, 1

def fitness_v3(sc, rv):
    p = -6.0 if sc.get("inert") else max(-6, min(6, sc["R"] / PSCALE))
    return p + (1 - float(rv["overlap_nearest"])) + (float(rv["novelty"]) - 1) / 4

def diag(sc, tag="prefetcher"):
    m = sc["metrics"]; obj = "coverage gain" if METRIC == "covgain" else "IPC gain"
    def one(p, lab):
        return (f"{lab}: IPC {p['gain']:+.2f}% vs IP-stride, coverage {p['cov']:.1f}% of no-prefetch L1D load misses ({p['covgain']:+.2f} points vs IP-stride), "
                f"accuracy {p['acc']:.1f}%, late {p['late']:.1f}% of used prefetches, {int(p['issued'])} prefetches fetched, {int(p['useless'])} useless fills "
                f"(evicted unused), {int(p['dropped'])} requests refused, memory-level load misses {p['dram_miss_change']:+.1f}% vs no prefetching")
    head = (f"{tag}: INERT (fewer accepted, non-redundant prefetch requests than 1% of loads; scored as a loss). " if sc.get("inert") else "")
    note = " (IPC is the objective; coverage, accuracy and the other counters are DIAGNOSTIC ONLY, NOT THE OBJECTIVE)" if METRIC == "gain" else ""
    phs = "; ".join(one(p, f"phase {i}") for i, p in enumerate(m["ph"]))
    return (head + f"{tag}: robust {obj} score {sc['R']:+.3f} (mean phase {obj} {sum(sc['phv'])/len(sc['phv']):+.3f}, worst phase {sc['worst']:+.3f}){note} | "
            + ("stage 1, phase 0 only: " if sc.get("first") else "whole window: ") + one(m, "total").split(": ", 1)[1] + " | " + phs)

def facts(R):
    N, S, L = R["none"]["tot"], R["ip_stride"]["tot"], R["next_line"]["tot"]
    nl = P.derive(R["next_line"], R)
    t = (f"450.soplex search window (2M instructions warm-up, 6M measured, {KPH} phases): no prefetching IPC {P.MEAS/N['cycles']:.3f}, "
         f"{int(N['loads'])} loads, {int(N['miss'])} L1D load misses ({100*N['miss']/N['loads']:.1f}% of loads), {int(N['dram'])} of them miss down to memory. "
         f"IP-stride reference IPC {P.MEAS/S['cycles']:.3f} ({100*(N['cycles']/S['cycles']-1):+.1f}% over no prefetching), removes {100*(1-S['miss']/N['miss']):.1f}% of the L1D load misses, "
         f"accuracy {100*(S['useful']+S['late'])/max(1,S['issued']):.1f}%, {100*S['late']/max(1,S['useful']+S['late']):.1f}% of its used prefetches late, {int(S['dropped'])} requests refused. "
         f"Next-line: IPC {nl['gain']:+.2f}% and coverage {nl['covgain']:+.2f} points vs IP-stride, accuracy {nl['acc']:.1f}%, {int(L['useless'])} useless fills.")
    if METRIC == "covgain":
        obj = ("\nThe score is COVERAGE: L1D load misses removed, in points of the no-prefetch misses, minus the same figure for IP-stride. A prefetch that is still "
               "in flight when the load arrives (late) counts as a miss. IPC is shown as a diagnostic.")
    else:
        obj = ("\nThe score is model IPC in % over IP-stride. REFERENCE TO BEAT: IP-stride (0 by definition); next-line is listed above. "
               "Coverage, accuracy, lateness and the other counters are diagnostics only, not the objective.")
    return ("VERIFIER FACTS (search window):\n" + t + obj +
            " The score is robust: the measured window is cut into "
            f"{KPH} disjoint phases and the score is the mean phase gain minus {LAM} times the loss in the worst phase, so a prefetcher must not lose to IP-stride in any phase.\n"
            "The prefetcher you write is the deployed program; there is no fallback. A prefetcher whose accepted, non-redundant prefetch requests are fewer than 1% "
            "of loads is INERT and gets the lowest possible score: the prefetcher must issue useful prefetches, not stay silent or gate its own mechanism off.")

# ---------------- knob tuning (unchanged rule, method's own R) ----------------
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
       by more than 0.03 points. Search window only; no LLM call. Returns (code, raw, n_evals, changes)."""
    best, bR, n, ch = code, base_raw, 0, []
    for name, _ in knobs(code):
        cur = dict(knobs(best)).get(name)
        if cur is None: continue
        cands = sorted({v for v in [cur // 2, cur * 2] + ([cur - 1, cur + 1] if cur <= 4 else []) if v >= 1 and v != cur})
        for v in cands:
            if n >= TUNE_MAX: break
            trial = setknob(best, name, v)
            if trial == best: continue
            sc, _, k = eval_code(trial, f"t{tag}"); n += 1
            if not sc: continue
            if sc["R"] > bR["R"] + 0.03: best, bR = trial, sc; ch.append(f"{name}={v}")
    if best is code: return None, None, n, ch
    raw, err, k = eval_code(best, tag + "r")          # rescoring of the changed result, as in V3 (raw only: no guard)
    return best, raw, n + k, ch

def show_v3(a, tag):
    return (f"{tag}: {a['name']}\n{diag(a['raw'], 'Measured prefetcher')}\n"
            f"Description: {a['desc']}\n```cpp\n{a['code']}\n```")

def select_v3(c):
    """Pre-fixed rule (V3/V4/V8), with raw R instead of guarded R (port rule 5): among archived programs (proposals and tuned variants)
       with in-loop overlap <= OVL_MAX, the highest raw robust R; if none qualifies, the highest raw R overall; first on ties."""
    A = [a for a in c.s["archive"] if a.get("raw")]
    if not A:
        out = dict(chain=c.dir, error="no fully evaluated prefetcher", src=None)
    else:
        ok = [a for a in A if float(a["rv"]["overlap_nearest"]) <= OVL_MAX]
        b = max(ok or A, key=lambda a: a["raw"]["R"])
        out = dict(chain=c.dir, it=b["it"], name=b["name"], src=b["src"], R=b["raw"]["R"], metric=METRIC, gain=b["raw"]["metrics"]["gain"],
                   covgain=b["raw"]["metrics"]["covgain"], inert=b["raw"]["inert"], overlap_loop=float(b["rv"]["overlap_nearest"]), qualified=bool(ok),
                   rule="max raw robust R, overlap<=%.2f" % OVL_MAX)
    json.dump(out, open(c.dir + "/selected.json", "w"), indent=1); return out

def call_log(c, it):
    import glob
    return [os.path.basename(x)[4:-5] for x in sorted(glob.glob(f"{c.dir}/calls/{it:03d}_*.json")) if ".failed" not in x]

def refresh(c):
    from pathlib import Path
    path = Path(c.dir) / "log.jsonl"
    if not path.is_file(): return
    records = [json.loads(l) for l in path.read_text().splitlines()]
    for r in records:
        if r["it"] < 1000: r["calls"] = call_log(c, r["it"]); r["n_llm"] = len(r["calls"])
    tmp = path.with_suffix(".tmp"); tmp.write_text("".join(json.dumps(r) + "\n" for r in records)); os.replace(tmp, path)
