# MOSAIC Search Round 29 · 2027-01-01

**Experiment:** fill-normalized queue-sensitive replacement and bounded retrospective clean-victim feedback. This is a new continuation round, not a manuscript version number.

## Setup

Full single-core ChampSim at pinned revision `c411b88755a341f4795993c194b76071e4fbdc55`; 512 KiB, 16-way LLC, prefetchers disabled. Frozen setup, performance-only controller comparison and all candidate mechanisms in [PLAN.md](PLAN.md), [catalog.json](catalog.json), and [policy.cc](policy.cc). All simulations measure instructions and cycles; total and demand hit rate are separately derived from the corresponding counters. Training used mcf, canneal and cactu_s3477, two runtime seeds, 200k warmup and 1.4M ROI; selection used three paired controller seeds, eight proposal evaluations per arm. The diagnostic stage used 400k warmup and 2.5M ROI on five phases with three runtime seeds, including four exact reused phases and one previously unused Facesim phase from an already seen workload family. Official Radii acquisition returned HTTP 429 and did not produce a usable trace. See exact trace IDs, source and slice hashes and windows in [acquisition.json](acquisition.json) and [previous-workloads.csv](previous-workloads.csv).

The MOSAIC controller here is a deterministic ridge controller with a representation-distance bonus, not a fresh LLM search. The performance-only controller uses the same predictor without the bonus; nearest and uniform are additional budget-matched local controls. The candidate catalogue was supplied by the assistant; no model endpoint was called and model/checkpoint-specific logs are not claimed. Exact controller states and proposal paths: [menus.json](menus.json), [proposals.csv](proposals.csv), [selected.csv](selected.csv). Similarity means cosine over static mechanism-family tags; no numerical comparison with the unverified v1 curve, no attempt to fit its trend, and no independently measured idea-overlap scores.

The feedback mechanism stores one actual displaced clean line per set for eight full replacements. Demand return increments credit; expiry without an observed demand return decrements it; asymmetric gain is +2/-1. These are censored observations, not counterfactual proof. Credit changes the writeback-pressure threshold. Logical extra ghost state 4.5 KiB; allocated auxiliary arrays 5 KiB, not an RTL area/power result. Epoch counter logical state 640 B, allocated 1.5 KiB. See [REVIEW.md](REVIEW.md) for mechanism comparison to prior work independently of performance.

## Artifact navigation

- [Frozen plan](PLAN.md), [simulator and policy source provenance](source.sha256), [configuration](config.json), [reproduction steps](REPRODUCE.md), [attempts](ATTEMPTS.md).
- [Per-run manifest](run-manifest.jsonl), [lossless full logs](full-logs/README.md), [counters](counters/), [auxiliary invocation manifest](auxiliary-manifest.jsonl), [SHA-256 inventory](SHA256SUMS). Complete safe simulator stdout/stderr and all counters are preserved. No trace/executable binaries or confidential model context are published.
- [Aggregate and workload results](aggregate.csv), [ablation](ablation.csv), [selected-policy evaluation](selected-confirmation.csv), [matched controller comparison](arm-aggregate.csv), [per-workload selected-controller margins](paired-search.csv), [partitioned diagnostics](partition-aggregate.csv).
- [Measured IPC and counters](ipc-and-labels.svg), [all recorded controller trajectories](similarity.svg), and [validation](validation.log).

## Measured outcomes

All 495 planned simulator invocations completed: 12 parity, 138 training, 345 diagnostics (23 policies × five phases × three runtime seeds). Six old/new parity pairs agreed exactly on instructions, cycles, and total/load/RFO LLC counters. The five phases include four development repeats, so this is not an independent held-out validation. Every Facesim run had the same IPC (2,500,000/7,918,911 = 0.3156999744), zero total/demand hits; its 964 RFO accesses and no other LLC accesses offer no useful evidence of replacement improvement.

Five-phase paired-geometric IPC gains (%) and arithmetic mean hit-rate differences (percentage points) relative to LRU:

| Policy or controller-selected policy | IPC vs LRU | IPC vs SHiP++ | IPC vs Hawkeye | IPC vs R28 no-life |
|---|---:|---:|---:|---:|
| R28 native / R29 native / ghost observe-only | +2.117 | +2.314 | +2.299 | +0.015 |
| R28 no-life | +2.101 | +2.298 | +2.283 | 0.000 |
| Fixed 24, no life | +2.100 | +2.298 | +2.283 | −0.001 |
| Symmetric ghost credit | +1.961 | +2.158 | +2.143 | −0.137 |
| Asymmetric ghost, no life | +1.940 | +2.137 | +2.122 | −0.158 |
| MOSAIC selected (3 paired chains) | +1.980 | +2.177 | +2.162 | −0.118 |
| Performance-only / nearest selected | +1.940 | +2.137 | +2.122 | −0.158 |
| Uniform selected | +1.982 | +2.179 | +2.164 | −0.117 |
| SHiP++ | −0.193 | 0 | −0.015 | −2.247 |
| Hawkeye | −0.178 | +0.015 | 0 | −2.232 |

MOSAIC selected the same policy as performance-only in two of three paired chains. Its matched advantage is only +0.0400% versus performance-only (uniform +0.0413%); below the required 0.5%. The best IPC is exactly the inherited native policy and the non-learning observation-only ablation. Native vs LRU per phase: raytrace +2.471%, WRF +8.438%, streamcluster −0.067%, BC and Facesim both 0%; four reused phases alone +2.653%. Native total LLC hits change −4.586 pp and demand −0.040 pp, so the IPC effect does not arise from an aggregate hit-rate increase. Removing the queue rule reduces aggregate IPC gain to +0.145%. Search result not a newly discovered design win.

**Mechanism diagnosis.** The fixed-high, inherited all-access and symmetric fill-only policies all selected high threshold at 178,844 decisions and produced identical aggregate IPC (+1.774% over LRU). Weighted fills reached mid/low threshold at 14,447/1,444 decisions; epoch bins at 18,924/4,058; neither improves over native. The observe-only ticket had 5,518 openings: four demand returns, 4,046 expirations and 1,468 live at finish. Symmetric feedback had 5,749 openings: four demand returns, 4,053 expirations and 1,692 live. Asymmetric no-life had 5,769 openings: three returns, 4,101 expirations and 1,665 live. Feedback substantially lowers the threshold but the overwhelming expiry imbalance makes it a poor credit signal; both learning variants regress relative to observe-only. Counts include warmup and ROI. Expiry is not observed benefit; one cannot infer causal benefit from the absent return. Seed repetition does not create independent workloads. Partitioned results and every per-workload and per-seed row remain available. There is no qualifying new positive or substantially distinct performance-supported mechanism. No manuscript changes.

Next test: preregister a longer and varied pressure-sensitive phase on genuinely unused workload families. Prioritize direct comparison of long-horizon/probabilistically censored demand-return observations against an equal-cost observe-only control, with balanced or abstaining feedback instead of treating expiry as a positive label. Require fresh trace turnover before scoring that validation suite, match the budget across controllers, and retain all failures.

## Historical backups

Round 29 also backfilled 744 exact accessible historical run records from R15–17 (654 completed records and 90 existing-status records, not 744 newly executed simulations); 30 auxiliary log records. Historical missing timing or invocation metadata remains explicitly marked. Older R1–14 raw-record reconciliation is still pending; preexisting summaries alone do not establish complete per-invocation coverage.
