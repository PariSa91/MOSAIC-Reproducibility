"""MOSAIC V3 (method v3) for L1D prefetchers: propose_v3 / submit_v3 / select of ctl_v3.py over pfbase.py (metric covgain).
   python3 ctl_pf_v3.py propose v3 <rep> | submit v3 <rep> <gen.json> <rv.json> | memory v3 <rep> <mem.json> | select v3 <rep>"""
import sys, os, json, re, hashlib, fcntl
import pfbase as V
V.METRIC = "covgain"

def propose_v3(c):
    s = c.s
    if s.get("memreq"): return dict(action="memory", it=s["it"] - 1, text=s["memreq"])
    if s["it"] >= V.ITERS: return dict(action="done")
    if s["pend"]:
        if s["pend"].get("repair"): return s["pend"]["repair"]
        return dict(action="generate", it=s["it"], kind=s["pend"]["kind"], text=s["pend"]["text"], tried=V.tried(c), stall=s.get("stall", 0) >= 2)
    mem = s["mem"]; kind, parents = "start", []
    if not s["archive"]:
        body = V.mem_block(mem) + "\n\n" + V.START
    elif s["b"] <= 0 and len(s["archive"]) >= 2:
        pool = c.top(V.TOPM); A = pool[0]
        B = max([p for p in pool[1:] if p["rv"] is not A["rv"]] or pool[1:], key=lambda p: float(p["rv"]["novelty"]) - float(p["rv"]["overlap_nearest"]))
        body = (V.mem_block(mem) + "\n\n" + V.novelty(mem) + "\n\n" + V.show_v3(A, "PARENT A") + "\n\n" + V.show_v3(B, "PARENT B") +
                "\n\nTASK: CROSSOVER. Merge complementary mechanisms. The child must keep identifiable building blocks from both parents.")
        kind = "crossover"; parents = [A["it"], B["it"]]; s["b"] = V.B0
    else:
        P = c.get(s["parent"])
        body = (V.mem_block(mem) + "\n\n" + V.novelty(mem) + "\n\n" + V.show_v3(P, "PARENT PREFETCHER") +
                "\n\nTASK: REFINE the parent prefetcher, addressing one or two weaknesses. Use the verifier diagnostics: the phases where it loses to IP-stride, "
                "accuracy versus lateness and useless fills, refused requests, and the change in memory-level misses.")
        kind = "exploit"; parents = [P["it"]]
    body += "".join("\n\n" + V.review_note(c.get(i)) for i in parents) + V.ngoal()
    text = "\n\n".join([V.CONTRACT, V.exemplar(), V.GOAL.replace("GOAL: maximize", "GOAL: maximize the robust version of") + "\n\n" + V.facts(V.refs()), body])
    s["pend"] = dict(kind=kind, parents=parents, tries=0, text=text); c.save()
    return dict(action="generate", it=s["it"], kind=kind, text=text, tried=V.tried(c), stall=s.get("stall", 0) >= 2)

def submit_v3(c, f, rvf):
    s = c.s; rv = json.load(open(rvf)); o = json.load(open(f)); pend = s["pend"]
    code = re.sub(r"^```\w*\n|\n```\s*$", "", o["code"].strip()); it = s["it"]
    src = f"{c.dir}/code/{it:03d}_{pend['tries']}.cc"; open(src, "w").write(code)
    exe = f"/tmp/pf_{os.path.basename(c.dir)}_{it}_{os.getpid()}"
    ok, err = V.build(src, exe)
    if os.path.exists(exe): os.remove(exe)
    if not ok and pend["tries"] < V.RMAX:
        pend["tries"] += 1
        pend["repair"] = dict(action="repair", it=it, tries=pend["tries"], text=V.CONTRACT + "\n\nThe following code failed to compile. FIX COMPILATION ONLY. "
                              "Do not redesign. Do not rename.\n\nCODE\n```cpp\n" + code + "\n```\n\nCOMPILER DIAGNOSTIC\n" + err)
        c.save(); return pend["repair"]
    raw, err2, nev = V.eval_code(code, f"{os.path.basename(c.dir)}_{it}") if ok else (None, "compile: " + err, 0)
    rec = dict(it=it, method=c.m, rep=c.rep, kind=pend["kind"], parents=pend["parents"], tries=pend["tries"], compiled=ok,
               inert=raw["inert"] if raw else None, name=o["name"], desc=o["description"],
               sha=hashlib.sha256(code.encode()).hexdigest()[:12], src=src, sim_evals=nev, tune_evals=0,
               metrics=raw and raw["metrics"], R=raw and raw["R"], raw=raw, error=None if raw else str(err2)[:300], rv_loop=rv, card=o.get("card"))
    logs = [rec]; nxt = "next"; extra = {}
    if raw:
        fit = V.fitness_v3(raw, rv); rec["fit"] = fit
        prevbest = max([a["raw"]["R"] for a in s["archive"]] or [-1e9])
        a = dict(it=it, name=o["name"], desc=o["description"], code=code, fit=fit, rv=rv, raw=raw, src=src)
        s["archive"].append(a)
        if raw["R"] > prevbest and not raw.get("inert"):          # knob tuning of a new chain-best mechanism
            tc, traw, n, ch = V.tune(code, raw, f"{os.path.basename(c.dir)}_{it}")
            rec["tune_evals"] = n
            if tc and traw:
                tsrc = f"{c.dir}/code/{it:03d}_t.cc"; open(tsrc, "w").write(tc)
                tfit = V.fitness_v3(traw, rv)
                s["archive"].append(dict(it=1000 + it, name=o["name"] + " (tuned)", desc=o["description"] + " Knobs tuned: " + ", ".join(ch),
                                         code=tc, fit=tfit, rv=rv, raw=traw, src=tsrc, tuned_from=it))
                logs.append(dict(it=1000 + it, method=c.m, rep=c.rep, kind="tuned", parents=[it], tuned_from=it, changes=ch, src=tsrc, compiled=True,
                                 inert=traw["inert"], name=o["name"] + " (tuned)", desc=o["description"] + " Knobs tuned: " + ", ".join(ch), tries=0, sha=hashlib.sha256(tc.encode()).hexdigest()[:12], metrics=traw["metrics"], R=traw["R"], raw=traw, fit=tfit, rv_loop=rv,
                                 calls=[], n_llm=0, error=None))
                fit = max(fit, tfit)
            elif tc: rec["tune_rescore_failed"] = True
        gain = max(0, fit - s["best"]) if s["archive"][:-1] else 0
        s["b"] = s["b"] + 2 if gain > V.EPS else s["b"] - 1
        s["stall"] = 0 if (gain > V.EPS or o.get("card")) else s.get("stall", 0) + 1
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
        extra["text"] = ("A new prefetcher was simulated.\n\n" + (f"PARENT {prev['name']}: {prev['desc']}\n{V.diag(prev['raw'])}\n" if prev else "") +
                         f"CHILD {o['name']}: {o['description']}\n{V.diag(raw)}\n" + (f"Knob tuning found: {', '.join(logs[-1]['changes'])} -> robust score {logs[-1]['R']:+.3f}\n" if len(logs) > 1 else "") +
                         "\n" + V.mem_block(s["mem"]) + "\n\n" + V.review_note(a) +
                         "\nRecord lessons about which mechanisms gain or lose in which phases, coverage versus accuracy, lateness and useless fills, which ideas reviewers already know and which directions are still open.")
        s["memreq"] = extra["text"]
    else: s["b"] -= 1
    s["it"] += 1; s["pend"] = None; c.save()
    with open(c.dir + "/log.jsonl", "a") as fh:
        for r in logs: fh.write(json.dumps(r) + "\n")
    V.refresh(c)
    return dict(action=nxt, it=it, R=rec["R"], inert=rec["inert"], compiled=ok, kind=rec["kind"], **extra)

if __name__ == "__main__":
    action, m, rep, *args = sys.argv[1:]; assert m == "v3"
    with open(f"/tmp/pflock_{m}_{rep}", "a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        c = V.Chain(m, rep); c.rep = rep
        if action == "propose": out = propose_v3(c)
        elif action == "submit": out = submit_v3(c, *args)
        elif action == "memory": out = V.memory(c, args[0]); V.refresh(c)
        elif action == "select": V.refresh(c); out = V.select_v3(c)
        else: raise ValueError(action)
        print(json.dumps(out))
