# Automated MOSAIC search: Round 03

The original frozen plans, search histories, policy implementations, counters, source/input hashes, successful and unsuccessful runs, analysis and figures are included where retained.
The retained model logits and actual prompt format for static local model priors are in qwen.json and smol.json; search controllers reuse the prior rather than making new LLM calls at every step. Inspect the frozen plan and code. 

## Download and inspect

[Complete public-safe records](round-03-records.zip). The ZIP preserves original relative paths; independently check every included file against [contents.csv](round-03-contents.csv). Selected plans and results are provided below where retained. Reuse the exact compiler/simulator configuration and input-source hashes in the plans, scripts and logs; acquire trace data independently under the source license. Original trace binaries, weights, executable binaries and third-party reference-source copies are excluded. Original upstream/source manifests can reference omitted dependencies. No missing prompts, model identity, results or measurements are reconstructed.

Included files: 481; potential secret/non-text exclusions: 0.


---

# Round 03 frozen protocol — 26 Dec 2026
Question: when a victim is compared against multiple possible evictions, is waiting for all alternatives helpful, or does settling each comparison independently improve generalization? A second supplied variant discounts events near expiration, a proxy for recency of evidence (not miss latency).
Implementation:
* Group (G): reproduce the Round 02 group updates exactly. Pair (P): resolve each distinct alternative once, at the first reuse of either resident or evicted address; censor only the affected comparison if the alternative itself is replaced before resolution. Each pair gets 12/N ticks, where N is the actual initial number of distinct alternative signatures. Aggregate per-ticket absolute transfer budget <=12 ticks per side, equal to G's maximum. Deadline-pair (D): same, discount late resolutions to half (minimum 1 tick). Record comparisons, censor, expiry, writes, saturation, transfer magnitude and disagreements. Same shared candidate ordering, counter table size, ticket representation and horizon for G/P/D. G can redistribute 12 ticks over remaining alternatives; number of updates can differ. No cycles are measured in replay; fill lifetime is not exposed miss latency.
* K=5 adds page signature conditioned on set pressure as a supplied alternative. Existing key options and grammar unchanged. Eight-digit ID BSKNHWJC, C=0 G,1 P,2 D; when N=0 use C=0. All eligible candidates available to each unrestricted arm.
* Search arms: MOSAIC (novelty bonus), Control (performance-only; same generator, same crossover, static prior), NoModel (MOSAIC with zero static prior), Replay, Elite, Branch (same simplified historical controllers), GroupOnly (MOSAIC restricted to G). Four frozen seeds 4021–4024; 47 measured proposals plus the same initial candidate, 16 menu choices. Same training replay streams and objective as R2: half mean, half minimum of ratios of demand hits to common seed over omnetpp/soplex; earliest maximum, deterministic tiebreak. Static saved SmolLM and Qwen priors alternate by seed; no new model inference or code authorship. Selection independent of evaluation. Also nominate same G, P, D and no-credit variants of MOSAIC winners, plus the highest-training-fitness active independent learner per seed if the primary winner is not one. No reselection on evaluation. 
* Reference similarity: same six-block representation with R2 bank and a new comparator for independent pair learning. Preserve both banks and old trajectories. Screen is mechanism-only before any measurements, not actual conference review or code cosine. Similarity cutoffs descriptive. No claim of prior-art absence. Primary implementation contribution must be isolated by paired identical-ID learner mode ablations.
* Run full ChampSim c411b887, single core 512 KiB 16-way, 64-byte, no prefetchers. Verify trace and binary digests. W1 and W2 of five R2 applications, 200k warmup, 2.2M instructions measured; same workload/trace/window for all. Previously used, development only. Native LRU, SHiP++, Hawkeye; previous R2 selected MOSAIC policies rerun using original plugin and same evaluation windows; adapter parity. Report all seeds/workload windows, exact instructions/cycles, LLC total and demand hit rates, confidence scope, all outcomes. Runtime measured separately, no hardware timing or power model. 
* Seek genuinely fresh trace windows only if verified accessible, before examining evaluation results. If none, don't label as fresh. 
* Milestone: >=2% geomean IPC over LRU and >=0.5% vs each stronger baseline and Control, verified on fresh workload holds across seeds with substantive originality. A development-only result cannot satisfy the milestone.


---

# Round 03 results — 26 Dec 2026
**Decision: continue.** 400 verified full ChampSim simulations; 0 unavailable. Pooled MOSAIC IPC gain +0.910% over LRU, +0.028% vs SHiP++, +0.046% vs Hawkeye and +0.029% vs the performance-only control (2 wins, 2 losses, 0 ties). Previous Round 02 +0.838% over LRU. Pair vs group (matched IDs) +0.079%; deadline vs pair +0.070%. All previously used applications; no fresh verification. The criterion is not met. 
- Four seeds, seven search arms; 1,316 proposals, 789 distinct evaluated policies, verified against optimized and UBSan replay; all 338 group policies with unchanged keys agree exactly with Round 02.
- All outcomes are logged; selection was frozen before simulator evaluation. Replay demand-hit fitness is not IPC.
- Plot shows raw mechanism-cosine trajectories with the frozen Round 02 and extended reference banks; no novelty-zone crossing (< 0.55). Prior art and the supplied components are detailed in MECHANISM-REVIEW.md.
- Metadata overhead: fixed 1,261,808-byte simulator policy state; pair and deadline share group ticket capacity and representation. Group vs pair scans/victim 6.566 vs 12.503, writes/victim 0.0310 vs 0.1311. MOSAIC resolved 110,856 pair outcomes (106,688 victim-first vs 4,168 alternative-first), censored 2,973,218 pairs and expired 1,317,294; pending comparisons at simulation end remain censored by run end. These counters include warmup. Object size is not synthesized hardware cost. 
- MOSAIC vs Branch -0.0077%, vs Replay +0.0005%; no consistent controller advantage. MOSAIC total hit-rate margin over LRU -1.8140 pp; demand +0.0507 pp. The new region-pressure signature appeared in ten MOSAIC proposals but zero nominations across arms.
- See summary.csv, paired.csv, ratios.csv for every per-workload/window/seed result and matched ablations. 
- Next experiment: a confidence-gated, cost-aware controller with smaller queue, matched storage and sampling, evaluated on independent workloads before claiming generalization.


---

# Mechanism-only assessment (fixed rubric; not an independent human review)

This round's implemented design was supplied by the investigator. Search chooses local ordering, ordinary signature update, signature inputs, number of alternatives, horizon, blend, insertion age, and credit learner. It does not invent the learner. The two static model priors are existing saved outputs: no new LLM code generation/inference. Assessment examines the mechanism without any IPC, run identity, bonus, or selection outcome.

| Mechanism | Closest precedent | Distinction / limitations | Grade (0–3) |
|---|---|---|---:|
| Familiar resident ordering and signature predictor | SHiP (Wu et al., MICRO 2011) | Reuse counters, PC/region and history signatures are established. Conditioning region signatures on set pressure is an incremental context feature. | 0 |
| One alternative compared at its first return | HALP (Song et al., NSDI 2023), earlier MOSAIC | HALP re-ranks cache eviction candidates and learns from pairwise later references in a video-cache setting. Distinct use of set-local bounded ghost identities and small saturating signature counters is an adaptation, not an independent new principle. | 1 |
| A group of alternatives, with settlement conditional on remaining alternatives | Round 02, group ranking and pairwise normalization | Shared timing and signed listwise budget are a testable recombination. Retain the prior assessment; no priority claim. | 2 |
| Independent bounded contests with fixed per-alternative credit | HALP, prior MOSAIC pair learner | Shared candidates and ghost tag, separate censoring and settlement for each retained signature, fixed total possible credit rather than all-alternative waiting. Specifically distinguishes observation timing from storage amount. A matched learner test, not clearly a substantially novel mechanism. | 2 (testable recombination; arguably 1 relative to HALP) |
| Deadline-weighted pair credit | Above, time-sensitive reuse prediction | Discounts evidence with fewer fills left, an age proxy; does not measure exposed stall cost or miss latency. | 2 (engineering combination; arguably 1) |

The numerical screen is a six-block functional token cosine, not a source-code cosine or a human reviewer grade. Relative to v1 its thresholds are descriptive and do not demonstrate original published crossings. R2 and extended reference banks are both retained; no fitting to the original curve.

References:
1. Wu et al., "SHiP: Signature-Based Hit Predictor for High Performance Caching," MICRO 2011. https://istc-cc.cmu.edu/publications/papers/2011/SHiP_abs.shtml
2. Song et al., "HALP: Heuristic Aided Learned Preference Eviction Policy for Efficient Video Caching," NSDI 2023, section 3.2. https://www.usenix.org/system/files/nsdi23-song-zhenyu.pdf
3. Jain and Lin, "Back to the Future: Leveraging Belady's Algorithm for Improved Cache Replacement," ISCA 2016. https://class.ece.iastate.edu/tyagi/cpre581/papers/ISCA16Belady.pdf
4. Previous group-learning mechanism and full literature comparison: Round 02 mechanism-review.md in the preserved input archive.

This is analyst-authored, prior-art-informed assessment; no independent expert panel or proof of novelty.
