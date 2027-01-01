# MOSAIC continuation round 28 — which inherited mechanism drives IPC?
January 1, 2027. Full ChampSim: 354 completed invocations (12 old/new parity, 114 development, 228 diagnostic); zero failed simulator jobs. Three paired search seeds, two training runtime seeds, three diagnostic runtime seeds, 14 candidate configurations and five reference policies. No external inference calls; the assistant supplied the mechanism catalogue. The locked four diagnostic windows were already used in R26/R27, not independent held-out validation. External Athena archive returned HTTP 429. No replay or generated measurement.
 
## Measured results
Geometric mean ROI instructions/cycles over 12 matching seed/workload cases, independent of total or demand hit rates. Hit rate is arithmetic mean of individual measured LLC rates. Workloads: WRF, Raytrace, Streamcluster, Ligra BC; exact periods and source hashes in acquisition.json. Warmup 400k, ROI 2.5M; 512 KiB, 16-way, one core, no prefetcher.
 
| Policy | IPC | vs LRU | Total hit rate | Demand hit rate |
|---|---:|---:|---:|---:|
| LRU | 0.756400 | 0.000% | 27.731% | 0.496% |
| SHiP++ | 0.754577 | −0.241% | 21.101% | 0.592% |
| Hawkeye | 0.754716 | −0.223% | 21.207% | 0.606% |
| R27 native / all selected search arms | 0.776144 | +2.610% | 22.008% | 0.452% |
| R27 selected cold fixed-probe | 0.775699 | +2.551% | 22.341% | 0.452% |
| Life disabled (queue retained) | 0.776319 | +2.633% | 21.972% | 0.432% |
| Queue disabled (life retained) | 0.757479 | +0.143% | 27.805% | 0.590% |
| Both disabled | 0.757983 | +0.209% | 27.771% | 0.561% |
| Demand-reused clean victim filter | 0.776247 | +2.624% | 22.010% | 0.452% |
| Adaptive stream balance | 0.772998 | +2.194% | 22.857% | 0.465% |
| Stream balance + clean filter | 0.772884 | +2.179% | 22.860% | 0.465% |
| Stream balance without life | 0.776311 | +2.632% | 22.731% | 0.409% |
| Passive runner / cold / pooled learners | 0.776144 | +2.610% | 22.008% | 0.452% |
 
All three MOSAIC, performance-only, nearest and uniform chains chose native, so the matched search difference is 0.000% IPC. MOSAIC native is +2.858% over SHiP++ and +2.839% over Hawkeye; it is inherited, not newly invented. The best catalogue configuration (life disabled) is +0.023% vs native, not the frozen search nomination. It exceeds the guardless/life-only version but not meaningful new novelty.
 
## Factorial diagnosis
Restoring the queue rule with lifetime enabled raises IPC by 2.464% relative to the matched no-queue policy; with life disabled the queue effect is +2.419%. Lifetime itself changes IPC by −0.023% with queue and −0.066% without. Multiplicative interaction +0.044%, so the inherited queue-sensitive eviction mechanism explains most of the gain on these repeated windows. It lowers total LLC hit rate 5.797 points and dirty committed victims from 46,476 to 19,946 (policy counts include warmup). The queue-rule effect is +8.263% WRF, +1.798% Raytrace, +0.016% Streamcluster and 0% BC. This is not evidence the search controller itself causes these gains.
 
| Prior native vs LRU | WRF | Raytrace | Streamcluster | BC |
|---|---:|---:|---:|---:|
| IPC change | +8.386% | +2.441% | −0.157% | 0.000% |
 
The supplied signed stream-balance controller measured 259,518 demand and 68,676 writeback updates across the 12 cases. At all 178,688 candidate-selection invocations it selected the high threshold (24); low and middle thresholds were never observed. This degeneracy means the adaptive state did not exercise its intended regime switching here. Its additional 4 logical bits/set (256 B, 512 bytes simulator storage) did not establish a benefit: −0.405% IPC relative to native with life. A static threshold-24 matched ablation is needed to distinguish adaptation from threshold tuning. The no-repeat-probe learners obtained 223 or 226 order labels, including 211 stale, from about 10,300 opened tickets but permitted no changes. Compared to fixed probes they preserve native IPC (the runner +0.051%, cold +0.057%), not a novel IPC improvement. Existing two-slot logical ticket state is 24 KiB; no synthesized hardware numbers.
 
## Next experiment
Use a static threshold-24 reference, then a balance estimator normalized per fill epoch or per demand miss/writeback fill, rather than all demand accesses, with bounded independent sampled history. Predeclare minimum coverage of all pressure states and test effect on fresh trace windows/families; do not promote an inactive or fixed-threshold-equivalent mechanism as novel. Keep identical prior MOSAIC, LRU, SHiP++, Hawkeye, performance-only controllers, both components factorial, and no-probe observer. Seek actual LLM endpoints with captured model settings and prompts only when available, not surrogate controller names. No manuscript edits based on this repeat-development diagnostic; the milestone requires independent new workload families and an identifiable new contribution.
 
## Reproducibility
All source, complete counters, per-run logs, stable IDs, seed history, timing and failure status, selection plots and workload provenance are preserved. See PLAN.md, REVIEW.md, REPRODUCE.md, run-manifest.jsonl, auxiliary-manifest.jsonl, counters/, aggregate.csv, factorial.csv, ablation.csv, paired-search.csv, proposals.csv, menus.json, and similarity.svg. Tag cosine is structural prior-mechanism overlap, not an independent LLM idea-overlap measure or restored v1 curve. R18 (210) and R19 (216 incl diagnostic) original simulation logs separately backfilled and verified; auxiliary logs retained with unknown historic metadata explicitly marked. The private archive includes preceding rounds and private exact trace windows. No restricted trace or executable published.
