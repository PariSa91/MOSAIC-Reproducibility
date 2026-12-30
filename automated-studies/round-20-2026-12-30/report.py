"""Verify native records and make a report without changing selection."""
import csv,json,math,re
from collections import Counter
from pathlib import Path
from statistics import geometric_mean,mean

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

from run import D,catalog,refs,sha,sources

def read(name):
    with (D/f"{name}.csv").open() as stream:
        return list(csv.DictReader(stream))

def tabulate(name,rows):
    with (D/f"{name}.csv").open("w") as stream:
        writer=csv.DictWriter(stream,fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)

def report():
    measurements={}
    statuses={}
    for stage in ("training","fresh"):
        jobs=[json.loads(line) for line in (D/f"{stage}-jobs.jsonl").read_text().splitlines()]
        statuses[stage]=dict(Counter(r["status"] for r in jobs))
        by_job={(r["id"],r["app"],int(r["runtime_seed"])):r for r in jobs}
        assert len(by_job)==len(jobs)
        rows={}
        for row in read(f"{stage}-counters"):
            key=(row["id"],row["app"],int(row["runtime_seed"]))
            assert by_job[key]["status"]=="complete"
            native=D/"logs"/stage/("_".join(map(str,key))+".log")
            blob=sha(native)
            assert blob==row["log_sha256"]==by_job[key]["sha256"]
            text=native.read_text().split("Region of Interest Statistics",1)[1]
            roi=re.search(r"cumulative IPC:\s*[\d.]+ instructions:\s*(\d+) cycles:\s*(\d+)",text)
            assert tuple(map(int,roi.groups()))==(int(row["instructions"]),int(row["cycles"]))
            assert math.isclose(float(row["ipc"]),int(row["instructions"])/int(row["cycles"]),abs_tol=1e-13)
            assert by_job[key]["trace_sha256"]==sha(sources[stage][key[1]])
            rows[key]=row
        assert len(rows)==statuses[stage].get("complete",0)
        measurements[stage]=rows

    fresh=measurements["fresh"]
    selected=read("selected")
    grid=sorted({(w,s) for p,w,s in fresh})
    nominees={(r["arm"],int(r["runtime_seed"])):r["id"] for r in selected}
    arms=list(dict.fromkeys(r["arm"] for r in selected))
    def compare(rows, policy, base, cases):
        values=[]
        for w,s in cases:
            a=rows.get((policy(s),w,s))
            b=rows.get((base(s),w,s))
            if a and b:
                values.append(float(a["ipc"])/float(b["ipc"]))
        return len(values), (geometric_mean(values)-1)*100 if values else None

    aggregate=[]
    for workload in ["all",*sources["fresh"]]:
        cases=[(w,s) for w,s in grid if w==workload or workload=="all"]
        for arm in arms+catalog+refs:
            a=(lambda s:nominees[arm,s]) if arm in arms else (lambda s:arm)
            for control in refs+["Performance-only"]:
                b=(lambda s:nominees[control,s]) if control in arms else (lambda s:control)
                n,gain=compare(fresh,a,b,cases)
                aggregate.append(dict(workload=workload,arm=arm,control=control,matched=n,
                                      planned=len(cases),ipc_delta_pct=gain))
    tabulate("aggregate",aggregate)

    metrics=[]
    for stage,rows in measurements.items():
        for p in catalog:
            cases=sorted((w,s) for a,w,s in rows if a==p)
            for w in sorted({w for w,s in cases}):
                one=[(app,s) for app,s in cases if app==w]
                a=lambda s:p
                x=[rows[p,w,s] for _,s in one]
                suffix=re.search(r"\d+$",p)
                strict=f"strictctx{suffix.group()}" if suffix else "native"
                probe=f"carryprobe{suffix.group()}" if suffix else "native"
                regret=f"carryregret{suffix.group()}" if suffix else "native"
                def over(other):
                    return compare(rows,a,lambda s:other,one)[1]
                record=dict(cohort=stage,policy=p,workload=w,matched=len(x),
                            ipc_vs_original_censor_pct=over(strict),ipc_vs_probe_pct=over(probe),
                            ipc_vs_regret_pct=over(regret),ipc_vs_r19_pct=over("R19"))
                for k in ("Offers","Changes","Probes","Opened","Skipped","Victim","Retained","Censor","Expire","Writes","Live","CarryEvents","CarryTickets","CarryLabels","CarryVictimHits","CarryWrites"):
                    record[k.lower()]=sum(int(row.get(f"counter_race{k}") or 0) for row in x)
                assert record["offers"]==record["opened"]+record["skipped"]
                assert record["opened"]==sum(record[n] for n in ("victim","retained","censor","expire","live"))
                assert record["carryvictimhits"]<=record["carrylabels"]<=record["carrytickets"]<=record["carryevents"]
                assert record["carrywrites"]<=record["carrylabels"]
                metrics.append(record)
    tabulate("ablation",metrics)

    for stage,rows in measurements.items():
        for p,w,s in rows:
            if p in ("carryprobe16","carryprobe64","native"):
                previous="R18" if p=="native" else "probe16"
                assert (previous,w,s) in rows
                keys=("instructions","cycles","total_hit","total_miss","load_hit","rfo_hit","writeback_hit")
                assert all(rows[p,w,s][k]==rows[previous,w,s][k] for k in keys),(stage,p,w,s)

    proposals=read("proposals")
    fig,axs=plt.subplots(2,2,figsize=(8,5),sharex=True,sharey=True,layout="constrained")
    for ax,arm in zip(axs.flat,arms):
        for i,seed in enumerate((2001,2002,2003)):
            values=[r for r in proposals if r["arm"]==arm and int(r["seed"])==seed]
            ax.plot([int(r["step"])+1 for r in values],
                    [float(r["similarity"]) if r["status"]=="measured" else math.nan for r in values],
                    marker=["o","s","^"][i],linestyle=["-","--",":"][i],fillstyle="none",label=str(seed))
        ax.set(title=arm,xticks=range(1,9),ylim=(0,0.8))
        ax.grid(axis="y",alpha=.22)
    axs[0,0].legend(frameon=False,ncols=3,fontsize=8)
    fig.supxlabel("Proposal")
    fig.supylabel("Nearest reference mechanism cosine")
    fig.savefig(D/"similarity.svg")
    plt.close(fig)

    fig,axs=plt.subplots(1,len(sources["fresh"]),figsize=(11,4.4),sharey=True,layout="constrained",squeeze=False)
    display=["MOSAIC","Performance-only","Nearest","Uniform","R19","shippp","hawkeye",
             "carryprobe16","carryctx16","carryctx64","carryregret64"]
    for ax,workload in zip(axs.flat,sources["fresh"]):
        points=[next(r["ipc_delta_pct"] for r in aggregate if r["arm"]==p and r["workload"]==workload and r["control"]=="LRU") for p in display]
        ax.scatter(points,range(len(display)),c="#234767",marker="D",s=26)
        ax.set(yticks=range(len(display)),yticklabels=display,title=workload,xlabel="IPC vs LRU (%)")
        ax.axvline(0,color="#606060",lw=.8)
        ax.grid(axis="y",alpha=.20)
    axs[0,0].invert_yaxis()
    fig.savefig(D/"ipc.svg")
    plt.close(fig)

    out=["# MOSAIC Round 20 · Preserving demand feedback across writebacks","",
         "The incumbent and oldest-line challenger come from Round 19. The supplied change allows one timed comparison per set to survive writeback reinsertion of the evicted address. It does not change the decision merely because a writeback arrived. Full ChampSim instructions and cycles are the performance evidence. Policy event counters include warmup.","",
         f"Completed simulations by cohort: {statuses}. Source digests verified. Confirmation uses records [45M,48M) from {', '.join(sources['fresh'])}. Each execution seed on a workload shares the same held-out window. These workload families appeared in earlier research and the windows are held out from this study's selection.","",
         "| Controller | 1901 | 1902 | 1903 |",
         "|---|---|---|---|"]
    for arm in arms:
        out.append(f"| {arm} | "+" | ".join(nominees[arm,s] for s in (200021,200022,200023))+" |")
    out+=["","Paired geometric mean changes in IPC. See aggregate.csv for per-workload breakdown and coverage.","",
          "| Nomination | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 18 | vs Round 19 | vs performance-only |",
          "|---|---:|---:|---:|---:|---:|---:|"]
    for a in arms:
        selected_rows=[r for r in aggregate if r["arm"]==a and r["workload"]=="all"]
        out.append(f"| {a} | "+" | ".join("missing" if r["ipc_delta_pct"] is None else f'{r["ipc_delta_pct"]:+.4f}%' for r in selected_rows)+" |")
    out+=["","The policy keeps 12,296 native bytes for 512 comparison slots and eight counters. The new marker fits existing C++ slot padding. A packed hardware design needs one bit per set for this marker, or 64 bytes before layout overhead. The update path adds a writeback type check on a matching live ticket. Area, power and additional critical path delay were not synthesized.","",
          "The mechanism plot shows the binary-descriptor cosine to the nearest prior-art reference at every measured proposal. It is a qualitative check of the v1 Figure 2 hypothesis. It uses a different representation and cannot reproduce its scale. Overlaps and gaps are retained. No local or remote LLM was called, so there are no prompts, responses or model checkpoints for this round.",
          "","See [the verification and ablation tables](ablation.csv), [the IPC figure](ipc.svg), [the similarity figure](similarity.svg), and [the proposal history](proposals.csv)."]
    (D/"README.md").write_text("\n".join(out)+"\n")
    print(statuses)
    print("Carry-probe controls reproduce the fixed-probe timing and LLC counts. Native controls reproduce Round 18.")
    print("Verified ROI logs, accounting identities and trace digests.")

if __name__=="__main__":
    report()
