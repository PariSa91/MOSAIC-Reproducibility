"""MOSAIC V4 (method v4, metric covgain) and V8 (method v8, metric gain) for L1D prefetchers: ctl_v4.py / ctl_v5.py thought graph and
quality-diversity database over pfbase.py. V8 = V4 with the V5 changes mapped to the prefetch task (PORT_NOTES.md).
   python3 ctl_pf_v4.py propose <v4|v8> <rep> | submit <m> <rep> <it> <j> | memory <m> <rep> <mem.json> | select <m> <rep>"""
import hashlib, json, os, re, sys, random, fcntl, subprocess
import pfbase as V
from pathlib import Path

def dump(path, obj):
    tmp = str(path) + ".tmp"
    with open(tmp, "w") as f: json.dump(obj, f)
    os.replace(tmp, path)

# Nearest prior named by the reviewer, normalized to its entry in the 24-entry prior list of reviewer_pf.json (aliases grouped).
# Specific names first, generic ones (delta correlation, stream, stride, next-line) last.
FAM = [("stms", r"\bstms\b|sampled temporal"), ("sms", r"\bsms\b|spatial memory streaming"), ("isb", r"\bisb\b|irregular stream"),
       ("ipcp", r"\bipcp\b|instruction pointer classifier"), ("vldp", r"\bvldp\b|variable.length delta"),
       ("spp", r"\bspp\b|signature path|\bppf\b|perceptron"), ("bop", r"\bbop\b|best.offset"), ("mlop", r"\bmlop\b|multi.lookahead"),
       ("berti", r"berti"), ("pythia", r"pythia"), ("bingo", r"bingo"), ("dspatch", r"dspatch"), ("domino", r"domino"),
       ("triage", r"triage|triangel"), ("ampm", r"\bampm\b|access.map"), ("sandbox", r"sandbox"), ("imp", r"\bimp\b|indirect memory"),
       ("cdp", r"content.directed|\bcdp\b"), ("markov", r"markov"), ("fdp", r"\bfdp\b|feedback.directed"),
       ("ghb", r"\bghb\b|global history buffer|delta correlation|\bg/dc\b|\bpc/dc\b"), ("stream", r"stream"),
       ("stride", r"stride|reference prediction|\brpt\b"), ("nextline", r"next.?line|sequential|tagged")]

def family(rv):
    n = rv["nearest_prior"].casefold().strip()
    for k, pattern in FAM:
        if re.search(pattern, n): return k
    return n or "unknown"

def cell(a):
    return "none" if float(a["rv"]["overlap_nearest"]) <= V.OVL_MAX else family(a["rv"])

def elites(s):
    grid = {}
    for a in s["archive"]:
        k = cell(a)
        if k not in grid or a["fit"] > grid[k]["fit"]: grid[k] = a
    return sorted(grid.values(), key=lambda a: -a["fit"])

def schedule(it):
    return "Generate" if it < 5 else ["RefineBest", "Aggregate", "RefineOther", "Generate"][(it - 5) % 4]

QUESTIONS = [
    "What does the fill latency of earlier prefetches say about how far ahead to go? Turn the observed arrival time of prefetched lines into the decision of how far ahead to prefetch, without merely relearning a per-PC stride.",
    "What happens to a prefetched line after its first use? Can the moment a prefetched line is first used, or evicted unused, reveal which lines to fetch next or which requests to stop?",
    "What recurring contexts shared across many PCs or pages can generalize which lines will be needed next? Keep enough independent observations to avoid relying on rare coincidences.",
    "What cost does a useless prefetch impose on later demand misses? Use delayed evidence to infer which class of prefetch decisions removed more misses than it delayed or displaced.",
    "What should adapt when the workload changes phase? Infer the local cost of prefetching for one class of loads at the expense of another, rather than selecting between entire prefetchers."
]

def choose(c):
    s = c.s; it = s["it"]; E = elites(s)
    rng = random.Random(f"{c.dir}:{it}")
    op = schedule(it); source = "scheduled"; parents = []
    if op != "Generate" and not E: source = "empty-grid"; op = "Generate"
    if op == "Aggregate":
        if len({family(a["rv"]) for a in E}) >= 2:
            a = rng.choice(E); parents = [a, rng.choice([b for b in E if family(b["rv"]) != family(a["rv"])])]
        else:
            other = {}
            for a in s["archive"]:
                k = family(a["rv"])
                if k != family(E[0]["rv"]) and (k not in other or a["fit"] > other[k]["fit"]): other[k] = a
            if other:
                parents = [rng.choice(E), rng.choice(list(other.values()))]; source = "one-family-distinct-nearest-history"
            else: op = "Generate"; source = "no-distinct-family"
    elif op.startswith("Refine"):
        if op == "RefineOther" and len(E) < 2: source = "sole-cell"
        parents = [rng.choice(E[1:]) if op == "RefineOther" and len(E) > 1 else E[0]]
        op = "Refine"
    return dict(scheduled=schedule(it), kind=op, source=source, parents=[a["it"] for a in parents],
                families=[family(a["rv"]) for a in parents], parent_cells=[cell(a) for a in parents],
                examples=[a["it"] for a in E[:2]], grid_before={cell(a): a["it"] for a in E})

# V8 only (mapped from the V5 DEMAND_NOTE: demand/writeback distinction -> gain/covgain distinction).
IPC_NOTE = ("V8 OBJECTIVE (overrides any statement above about coverage): the score counts model IPC over IP-stride only, because the core stalls on the "
            "misses that are not removed in time. Coverage, accuracy and lateness do not count by themselves: a prefetch that removes a miss but arrives late, "
            "evicts a useful line or delays a demand miss at memory can lower IPC, and a missed prefetch for a load off the critical path costs little. "
            "The reference to beat is IP-stride, listed in the verifier facts.")

def tried(c):
    return "\n".join(c.s.get("history", [])) or "(none yet)"

def propose(c):
    s = c.s; it = s["it"]
    if s.get("memreq"): return dict(action="memory", it=it - 1, text=s["memreq"])
    if it >= V.ITERS: return dict(action="done")
    if not s["pend"]:
        edge = choose(c); op = edge["kind"]
        body = [V.CONTRACT, V.exemplar(), V.GOAL.replace("GOAL: maximize", "GOAL: maximize the robust version of"), V.facts(V.refs()),
                V.mem_block(s["mem"]), V.novelty(s["mem"])]
        body.append("Interface check: addr is a physical byte address; the line address is addr >> 6 and the L1D set is (addr >> 6) & 63. pf_operate sees only loads that reach the L1D; pf_fill sees every fill, demand or prefetch, load or store. A request for a line that is already in the L1D or on its way is accepted but fetches nothing. Check that a signal fires on most loads, that its evidence survives until a decision, and that integer scaling cannot flatten all scores to zero. A novel signal that rarely fires is not useful.")
        body.append("BEST-SHOT ELITES: best fitness per distinct reviewer cell. These are measured observations, not instructions to copy. Negative gains are losses.")
        for i in edge["examples"]:
            a = c.get(i)
            label = f"Elite {i} / cell {cell(a)}, fitness {a['fit']:.3f}"
            if i in edge["parents"]: body.append(label + " (shown as parent below)"); continue
            body.append(V.show_v3(a, label) + "\n" + V.review_note(a))
        for n, i in enumerate(edge["parents"]):
            a = c.get(i); label = f"PARENT {'AB'[n]} #{i} / cell {cell(a)}, fitness {a['fit']:.3f}"
            body.append(V.show_v3(a, label) + "\n" + V.review_note(a))
        body.append("Design for net extra misses removed in time. IP-stride already covers regular per-PC strides: the opportunity is EXTRA TIMELY COVERAGE without useless fills that evict useful lines or delay demand misses at memory. Think separately about how far ahead a prefetch must be issued to arrive in time and whether the line will be used at all. Infer which lines deserve a prefetch from repeated, observable evidence; don't merely prefetch the next lines. Make the new mechanism decide on most loads. Avoid issuing the same few requests over and over. Use at least one meaningful adjustable behavioral parameter (a literal integer #define or static const on its own line; safe at half and double the value, not an array size, mask or geometry). Keep all indices safe. Avoid overfitting to absolute addresses, names or instruction counts.")
        if c.m == "v8": body.append(IPC_NOTE)
        if op == "Generate":
            body.append("GENERATE: discover an untried mechanism family distinct from every built mechanism. Start with a specific regularity suggested by the verifier diagnostics; derive an online signal, update rule and prefetch rule. Target frequent, not exceptional, decisions. Seek an empty cell without sacrificing performance or novelty.")
            edge["question"] = s.get("generated", 0) % len(QUESTIONS)
            body.append("BRANCH QUESTION: " + QUESTIONS[edge["question"]])
        elif op == "Refine":
            body.append("REFINE ONLY PARENT A. Diagnose the bottleneck from its phase gains, coverage, accuracy, lateness, useless fills and refused requests. Improve the mechanism without losing its useful signal or hiding it behind a throttle. Return exact SEARCH/REPLACE edits against the PARENT A code instead of a complete file for this step.")
        else:
            body.append("AGGREGATE: make ONE mechanism with an identifiable contribution from BOTH parents' signals. Derive a joint decision, not a switch. Use the strengths and weaknesses in each parent's verifier diagnostics; correct the phases with losses. Keep both signals active on common decisions.")
        body.append(V.ngoal())
        s["pend"] = dict(**edge, tries=0, text="\n\n".join(body)); c.save()
    p = s["pend"]
    if p.get("repair"): return p["repair"]
    return dict(action="generate", it=it, kind=p["kind"], text=p["text"], tried=tried(c),
                parent_code=c.get(p["parents"][0])["code"] if p["kind"] == "Refine" else None)

def submit(c, it, j):
    s = c.s; p = s["pend"]
    if it != s["it"] or not p or j != p["tries"]: return dict(action="stale")
    o = json.load(open(f"{c.dir}/gen{it}_{j}.json")); rv = o["rv"]
    code = re.sub(r"^\x60\x60\x60\w*\n|\n\x60\x60\x60\s*$", "", o["code"].strip())
    stem = f"{c.dir}/code/{it:03d}"; src = f"{stem}_{j}.cc"; Path(src).write_text(code)
    tag = os.path.basename(c.dir) + f"_{it}"; exe = f"/tmp/pf_{tag}_{os.getpid()}"
    ok, err = V.build(src, exe); sc = rows = None
    if ok:                                         # stage 1: phase 0 only
        x, err = V.run(exe, first=True); os.remove(exe)
        if x: sc = V.score(x, first=True); rows = x["tot"]
    if not ok and j < V.RMAX:
        p["tries"] += 1
        p["repair"] = dict(action="repair", it=it, tries=j + 1, text=V.CONTRACT + "\n\nThe following code failed to compile. FIX COMPILATION ONLY. Do not redesign. Do not rename.\n\nCODE\n" + code + "\n\nCOMPILER DIAGNOSTIC\n" + err)
        dump(f"{c.dir}/diagnostic{it}_{j}.json", p["repair"]); c.save(); return dict(action="repair")
    inert = bool(sc and sc["inert"])
    raw = None; nev = 0
    if sc and not inert:
        raw, err, nev = V.eval_code(code, tag)
    status = "prefix_inert" if inert else "ok" if raw else "full_failed" if sc else "prefix_failed" if ok else "compile_failed"
    edge = {k: v for k, v in p.items() if k not in ("text", "repair")}
    rec = dict(it=it, method=c.m, rep=c.rep, **edge, compiled=ok, inert=(inert or bool(raw and raw["inert"])) if (sc or raw) else None,
               name=o["name"], desc=o["description"], sha=hashlib.sha256(code.encode()).hexdigest()[:12],
               src=src, status=status, stage1=sc, stage1_counts=rows, stage1_evals=int(ok), sim_evals=nev, tune_evals=0,
               metrics=raw and raw["metrics"], R=raw and raw["R"], raw=raw,
               error=err[:300] if err else None, rv_loop=rv, card=o.get("card"), edit=o.get("edit"), cell=cell({"rv": rv}), evaluation_trace=V.calls)
    records = [rec]
    if raw:
        prev = max([a["raw"]["R"] for a in s["archive"]] or [-1e9])
        rec["fit"] = V.fitness_v3(raw, rv)
        a = dict(it=it, name=o["name"], desc=o["description"], code=code, fit=rec["fit"], rv=rv, raw=raw, src=src)
        s["archive"].append(a)
        if raw["R"] > prev and not raw.get("inert"):
            tc, traw, n, ch = V.tune(code, raw, tag); rec["tune_evals"] = n
            if tc and traw:
                ts = stem + "_t.cc"; Path(ts).write_text(tc)
                b = dict(it=1000 + it, name=o["name"] + " (tuned)", desc=o["description"] + " Knobs tuned: " + ", ".join(ch), code=tc,
                         fit=V.fitness_v3(traw, rv), rv=rv, raw=traw, src=ts, tuned_from=it)
                s["archive"].append(b)
                records.append(dict(it=b["it"], method=c.m, rep=c.rep, kind="tuned", parents=[it], tuned_from=it, changes=ch, src=ts, compiled=True,
                                    inert=traw["inert"], name=b["name"], desc=b["desc"], tries=0, sha=hashlib.sha256(tc.encode()).hexdigest()[:12], metrics=traw["metrics"], R=traw["R"], raw=traw, fit=b["fit"], rv_loop=rv,
                                    cell=cell(b), n_llm=0, calls=[], error=None))
            elif tc: rec["tune_rescore_failed"] = True
    elif inert: rec["fit"] = V.fitness_v3(sc, rv)
    s.setdefault("history", []).append(f"#{it} {status} {family(rv)}; novelty {rv['novelty']}, overlap {rv['overlap_nearest']}: {rv['mechanism'][:260]}")
    s["grid"] = {cell(a): a["it"] for a in elites(s)}; rec["grid_after"] = s["grid"]
    if raw or inert:
        parents = "\n".join(V.diag(c.get(i)["raw"], f"Parent {i}") for i in p["parents"])
        result = V.diag(raw) if raw else V.diag(sc, "FIRST PHASE ONLY, INERT: no full evaluation")
        tune_note = ("Knobs tuned: " + str(records[-1]["changes"]) + " robust score " + str(records[-1]["R"])) if len(records) > 1 else ""
        s["memreq"] = "\n\n".join(["A new prefetcher was simulated.", parents, f"CHILD {o['name']}: {o['description']}", result, tune_note, V.mem_block(s["mem"]),
                                   V.review_note(dict(name=o["name"], rv=rv)), "Record lessons about which mechanisms gain or lose in which phases, coverage versus accuracy, lateness and useless fills, which ideas reviewers already know and which directions are still open."])
    s["it"] += 1; s["pend"] = None
    if p["kind"] == "Generate": s["generated"] = s.get("generated", 0) + 1
    with open(c.dir + "/log.jsonl", "a") as f:
        for r in records: f.write(json.dumps(r) + "\n")
    c.save(); V.refresh(c)
    return dict(action="submitted", it=it, status=status, R=rec["R"], tuning=rec["tune_evals"])

if __name__ == "__main__":
    action, method, rep, *args = sys.argv[1:]; assert method in ("v4", "v8")
    V.METRIC = "gain" if method == "v8" else "covgain"
    with open(f"/tmp/pflock_{method}_{rep}", "a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        c = V.Chain(method, rep); c.rep = rep
        if action == "propose": out = propose(c)
        elif action == "submit": out = submit(c, *map(int, args))
        elif action == "memory": out = V.memory(c, args[0]); V.refresh(c)
        elif action == "select":
            assert c.s["it"] == V.ITERS and not c.s.get("memreq")
            V.refresh(c); out = V.select_v3(c)
        else: raise ValueError(action)
        print(json.dumps(out))
