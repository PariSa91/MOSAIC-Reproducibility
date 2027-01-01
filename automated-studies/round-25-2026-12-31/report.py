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
                kind=next((q for q in ("runner","cold") if p.startswith(q)),None)
                strict=kind+"context" if kind else "native"
                probe=kind+"probe" if kind else "native"
                regret=kind+"regret" if kind else "native"
                def over(other):
                    return compare(rows,a,lambda s:other,one)[1]
                record=dict(cohort=stage,policy=p,workload=w,matched=len(x),
                            ipc_vs_signed_pct=over(strict),ipc_vs_probe_pct=over(probe),
                            ipc_vs_equal_pct=over(kind+"block" if kind else "native"),
                            ipc_vs_regret_pct=over(regret),ipc_vs_previous_pct=over("R24"))
                for k in ("Offers","Changes","Probes","Opened","Skipped","Victim","Retained","Censor","Expire","Writes","Live","CarryEvents","CarryTickets","CarryLabels","CarryVictimHits","CarryWrites","ChooserChecks","OldAgreement","GapRejected","ColdMissing","BlockUpdates","BlockResolved","BlockPermitted","BlockChanged","BlockMissUpdates","BlockVoteWeight","TimedLabels","TimedService","TimedIsolated","BlockCostExtra"):
                    key=f"counter_{k[0].lower()+k[1:]}" if k.startswith(("Block","Timed")) else f"counter_race{k}"
                    record[k.lower()]=sum(int(row.get(key) or 0) for row in x)
                assert record["offers"]==record["opened"]+record["skipped"]
                assert record["opened"]==sum(record[n] for n in ("victim","retained","censor","expire","live"))
                assert record["carryvictimhits"]<=record["carrylabels"]<=record["carrytickets"]<=record["carryevents"]
                assert record["carrywrites"]<=record["carrylabels"]
                assert record["blockpermitted"]<=record["blockresolved"]<=record["blockupdates"]//8
                assert record["blockchanged"]<=record["blockresolved"]
                if p.endswith(("block","cost","service","isolated","head","stricthead")):
                    assert record["blockupdates"]==record["writes"]
                    assert record["blockvoteweight"]==record["blockupdates"]+record["blockcostextra"]
                    assert record["timedisolated"]<=record["timedservice"]
                    assert record["timedlabels"]<=record["blockmissupdates"]
                for name in ("demandFills","headCycles","headLineSamples","headOnlySamples","headFills",
                             "headFillCycles","headFillOnly","headLabels","headOnlyLabels","headLabelCycles","headOnlyLabelCycles"):
                    record[name]=sum(int(row.get("counter_"+name) or 0) for row in x)
                assert record["headOnlyLabels"]<=record["headLabels"]<=record["timedlabels"]
                assert record["headOnlyLabelCycles"]<=record["headLabelCycles"]<=record["timedservice"]
                assert record["headFillOnly"]<=record["headFillCycles"]<=record["headLineSamples"]
                assert record["headFills"]<=record["demandFills"]
                record["ipc_vs_service_pct"]=over("runnerservice")
                metrics.append(record)
    tabulate("ablation",metrics)

    for stage,rows in measurements.items():
        for p,w,s in rows:
            if p in ("runneraudit","coldaudit","native"):
                previous="R24"
                assert (previous,w,s) in rows
                keys=("instructions","cycles","total_hit","total_miss","load_hit","rfo_hit","writeback_hit")
                assert all(rows[p,w,s][k]==rows[previous,w,s][k] for k in keys),(stage,p,w,s)

    proposals=read("proposals")
    fig,axs=plt.subplots(2,2,figsize=(8,5),sharex=True,sharey=True,layout="constrained")
    for ax,arm in zip(axs.flat,arms):
        for i,seed in enumerate((2501,2502,2503)):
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
    display=["MOSAIC","Performance-only","Nearest","Uniform","R24","shippp","hawkeye",
             "runnerprobe","runnerblock","runnerservice","runnerhead","runnerstricthead","coldhead","coldstricthead"]
    for ax,workload in zip(axs.flat,sources["fresh"]):
        points=[next(r["ipc_delta_pct"] for r in aggregate if r["arm"]==p and r["workload"]==workload and r["control"]=="LRU") for p in display]
        ax.scatter(points,range(len(display)),c="#234767",marker="D",s=26)
        ax.set(yticks=range(len(display)),yticklabels=display,title=workload,xlabel="IPC vs LRU (%)")
        ax.axvline(0,color="#606060",lw=.8)
        ax.grid(axis="y",alpha=.20)
    axs[0,0].invert_yaxis()
    fig.savefig(D/"ipc.svg")
    plt.close(fig)

    out=["# MOSAIC Round 25 · Head-of-ROB load feedback","",
         "Weight eviction feedback by cycles when an unresolved load at the ROB head has an outstanding request through the LLC. Compare this signal with service time, miss counts, and equal votes in the inherited eight-label block. The strict version counts cycles only when the head has a single outstanding memory operation. These observations do not measure all causal retirement delay.","",
         f"Completed simulations by cohort: {statuses}. Held-out windows are {', '.join(sources['fresh'])}. Three execution seeds per workload share the same trace window. Previously observed families are fresh phases only. No confirmations inform nomination. See acquisition.json for offsets, hashes and missing inputs.","",
         "| Controller | 2501 | 2502 | 2503 |",
         "|---|---|---|---|"]
    for arm in arms:
        out.append(f"| {arm} | "+" | ".join(nominees[arm,s] for s in (250021,250022,250023))+" |")
    out+=["","Paired geometric mean changes in IPC. See aggregate.csv for per-workload breakdown and coverage.","",
          "| Nomination | vs LRU | vs SHiP++ | vs Hawkeye | vs Round 24 | vs performance-only |",
          "|---|---:|---:|---:|---:|---:|"]
    for a in arms:
        selected_rows=[r for r in aggregate if r["arm"]==a and r["workload"]=="all"]
        out.append(f"| {a} | "+" | ".join("missing" if r["ipc_delta_pct"] is None else f'{r["ipc_delta_pct"]:+.4f}%' for r in selected_rows)+" |")
    out+=["","The replacement credit retains the 32-byte eight-context layout. Beyond Round 24, the instrument uses two 64-bit accumulators per LLC MSHR (512 bytes across 32 slots), a per-cycle bitmap, and statistics/ABI state. A hardware implementation would need a way to associate and communicate blocked loads across cache levels. No area, routing, timing or power was modeled.","",
          "The mechanism plot shows the binary-descriptor cosine to the nearest prior-art reference at every measured proposal. It is a qualitative check of the v1 Figure 2 hypothesis. It uses a different representation and cannot reproduce its scale. Overlaps and gaps are retained. No local or remote LLM was called, so there are no prompts, responses or model checkpoints for this round.",
          "","See [the verification and ablation tables](ablation.csv), [the IPC figure](ipc.svg), [the similarity figure](similarity.svg), and [the proposal history](proposals.csv)."]
    out += ["", "## Confirmation by workload", "",
            "| Workload | MOSAIC vs LRU | vs SHiP++ | vs Hawkeye | vs Round 24 | vs performance-only |",
            "|---|---:|---:|---:|---:|---:|"]
    def pct(value):
        return "missing" if value is None else f"{value:+.4f}%"
    for workload in sources["fresh"]:
        effects=[r["ipc_delta_pct"] for r in aggregate if r["workload"]==workload and r["arm"]=="MOSAIC"]
        out.append(f"| {workload} | "+" | ".join(map(pct,effects))+" |")
    out += ["", "## Feedback and matched ablations", "",
            "Counts sum the three held-out seed executions and include warmup.",
            "Native rows measure the opportunity before applying the learner. Head-labelled miss counts apply only to feedback consumed by an active weighted block.",
            "", "| Workload | Policy | Demand fills | Head-associated fills | Nonzero head labels | Nonzero strict labels | IPC vs equal votes | IPC vs fixed probe |",
            "|---|---|---:|---:|---:|---:|---:|---:|"]
    for m in metrics:
        if m["cohort"]!="fresh" or m["policy"] not in ("native","runnerblock","runnerhead","runnerstricthead","coldhead","coldstricthead"):
            continue
        out.append(f'| {m["workload"]} | {m["policy"]} | {m["demandFills"]} | {m["headFills"]} | {m["headLabels"]} | {m["headOnlyLabels"]} | {pct(m["ipc_vs_equal_pct"])} | {pct(m["ipc_vs_probe_pct"])} |')
    out += ["", "See [per-run hit rates](hit-rates.csv) and the [mechanism review](REVIEW.md)."]
    (D/"README.md").write_text("\n".join(out)+"\n")
    print(statuses)
    print("Passive controls and the unchanged policy reproduce the previous MOSAIC timing and LLC counters.")
    print("Verified ROI logs, accounting identities and trace digests.")

if __name__=="__main__":
    report()
