# Automated MOSAIC search: Round 04

The original frozen plans, search histories, policy implementations, counters, source/input hashes, successful and unsuccessful runs, analysis and figures are included where retained.
The retained model logits and actual prompt format for static local model priors are in qwen.json and smol.json; search controllers reuse the prior rather than making new LLM calls at every step. Inspect the frozen plan and code. 

## Download and inspect

[Complete public-safe records](round-04-records.zip). The ZIP preserves original relative paths; independently check every included file against [contents.csv](round-04-contents.csv). Selected plans and results are provided below where retained. Reuse the exact compiler/simulator configuration and input-source hashes in the plans, scripts and logs; acquire trace data independently under the source license. Original trace binaries, weights, executable binaries and third-party reference-source copies are excluded. Original upstream/source manifests can reference omitted dependencies. No missing prompts, model identity, results or measurements are reconstructed.

Included files: 367; potential secret/non-text exclusions: 0.


---

# Round 04 • 26 December 2026 • fixed before search
Question. Does remembering which opponent lost improve on the marginal reuse preferences of Round 03? Credit mode 3 retains the independent pair transfers of mode 1. In addition, train a signed table indexed by the unordered pair of insertion signatures. Orient by key order. On first reuse move three ticks toward the winner, saturating at ±12. If the tentative victim beats its highest eviction-score distinct-key rival by at least six learned ticks and their eviction scores differ by at most 2880, evict the rival instead. Recompute the alternatives of the actual victim. Never use unresolved comparisons for training. Count overrides, directional reads/writes and clipping. Use the same storage for mode 1, with pair override disabled. Include mode 3 with pair-only (no marginal) credit as a further ablation.
Search only multi-alternative policies (3 or 4), horizons 4 or 16 fills, B=1/2, S=1/2, K=0..5, W=0..2, J index 0..2. Mode 3 primary, mode 1 and no marginal as exact paired ablations. No choice of mode from test results. Start 11000010 from Round 03. Three independent menu seeds 5021–5023, 47 steps of 16 shared random candidates sampled without replacement per seed, fixed across controllers. Train on omnetpp and soplex callbacks with previous fitness 0.5 mean plus 0.5 min of demand hit ratios to start. Select earliest best among 47 for each arm. MOSAIC uses ridge regression on one-hot mechanism tokens with interaction terms (penalty 1, intercept fixed at training mean) and 0.10 times minimum token Hamming distance from history. Control same with zero bonus. KNN uses previous four-neighbor inverse distance model with same bonus. Random always chooses first. All choices ordered by menu on ties. Evaluate previous Round 03 winners 4021–4023, mapped by index only. Archive all guesses, trials and IDs. No LLM inference.
Full single-core ChampSim 512 KiB 16-way, no prefetch, common reference binaries and plugin. Primary five W2 applications (18M offset, 200k warmup, 2.2M ROI). Independent secondary check of first verified Athena downloads among all three requested traces (Ligra CF and PageRankDelta, PARSEC fluidanimate, 10M offset, 100k warmup, 1.1M ROI). If initial transfer timeout retry with longer timeout. Require complete published checksum, suitable 64-byte records and no wrap. Include no-turnover cases. Treat workloads as development, even new windows, because other project studies used these suites. If external access fails record gaps. No inspection to choose a subset. Evaluate every selected ID, matched ablations, native LRU, SHiP++, Hawkeye and LRU adapter parity. Deduplicate identical simulator jobs. Compute geometric mean of paired ROI instruction/cycle ratios equally across apps and seeds within each panel. Hit rates arithmetic mean in percentage points. Do not pool panels. Retain failures, withhold incomplete comparisons.
Similarity uses Round 03 six-block mechanism cosine with both fixed banks and additional tokens for the opponent mechanism. Report all steps and 0.78/0.55 cutoffs descriptively, no mapping to source cosine. No crossover event in fixed menus. Independent mechanism assessment without performance. Milestone requires fresh held-out workloads, +2% vs LRU, +0.5% vs each strong baseline and performance-only, replicated, with substantial distinctness and incremental contribution.


---

# MOSAIC Round 04 | 26 December 2026
**Continue.** The stream fallback helped more than the opponent-specific learner. None of the comparisons establish the milestone. All eight workloads are development data.

## Geometric mean IPC change (%)
Equal weights across applications and three search seeds. One simulation per distinct binary, mode, ID and input. The previous comparison uses the first three Round 03 winners. Control has the same menu, model and selection with zero exploration bonus. Modified controls include the identical fallback.

| Configuration | LRU | SHiP++ | Hawkeye | Matched control | Same policy without opponent lookup |
|---|---:|---:|---:|---:|---:|
| SPEC W2 primary | +0.919 | −0.051 | −0.183 | −0.098 | +0.086 |
| Athena primary | +0.571 | −3.928 | −3.722 | −0.160 | +0.026 |
| SPEC W2 exploratory fallback | +1.463 | +0.488 | +0.355 | +0.133 | +0.016 |
| Athena exploratory fallback | +3.888 | −0.760 | −0.547 | +0.152 | +0.012 |

Primary vs Round 03 was −0.040% on SPEC, +0.173% on Athena. Against nearest-neighbor selection the corresponding differences were −0.066% and −0.061%. Training fitness uses demand hits. IPC here is retired ROI instructions divided by cycles. Primary total/demand LLC differences from LRU were −1.636/+0.026 percentage points and +0.051/+0.127 respectively.

## Attribution and scope
The contingency rule was introduced after seeing that none of the selected MOSAIC policies learned any PageRankDelta preferences. After 32 consecutive fills in a set without a recorded hit, it chooses the most recently inserted line. Modified MOSAIC beat modified Control on two of three SPEC seeds and all three Athena seeds. Plain LRU with the same supplied rule already gained 1.100% and 3.039% over LRU. On PageRankDelta modified MOSAIC gained 8.880% vs LRU and tied modified Control, while LRU with the rule gained 8.889%. All three primary MOSAIC policies had zero demand hits there. The fallback reduced writeback hits from 17,781 to 14,071 while IPC rose. There is no evidence of improved demand reuse on this workload. Simulator timing, memory traffic and writeback handling warrant checking before inferring a hardware benefit. The 11.10% PageRankDelta shortfall in the primary run uses SHiP++ as denominator. SHiP++ was about 12.49% faster than primary MOSAIC. No turnover on namd or fluidanimate, both retained.

## Cost and originality
The supplied 4,096-entry table adds 4,096 bytes plus instrumentation to Round 03. The full C++ object is 1,265,944 bytes, increasing to 1,266,464 with the fallback. Storage for 32 tickets per set remains allocated even with shorter horizons. These are host object sizes. Timing, hardware storage optimization and power are unmodeled. Across the three nominees, SPEC had 356,728 lookups and 62,134 overrides in 665,665 valid evictions. Athena had 58,621 lookups and 2,120 overrides in 76,943. Fallback executed on 743,543/844,533 and 40,320/88,688 evictions respectively, including warmup. It can supersede an earlier override. The extra table has little measurable benefit once the fallback operates. The fallback resembles insertion policies that limit stream residency (Qureshi et al., ISCA 2007, https://jaleels.org/ajaleel/publications/isca2007-dip.pdf). Both mechanisms were supplied. Search only chose configurations.

## Figure 2
564 measured proposals, 346 distinct, all verified with UBSan. No missing steps. Mechanism cosine ranged 0.767–0.791 in all four controllers. MOSAIC averaged 0.7834 and Control 0.7821. Their scores tied on 88/141 matched steps. MOSAIC was lower on 18 and higher on 35. Its training fitness was lower on 72, tied on 27 and higher on 42. No proposal went below 0.55. This narrow grammar cannot establish the v1 source-code trend or test crossover dips. Each seed uses 47 shared menus without crossover. Prior methods remain in trajectories.pdf and in the nested originals.

## Next
Freeze a selector that distinguishes dirty streaming from useful demand reuse, compare against direct LIP and LRU plus the stream rule, and measure writeback traffic, queue occupancy and stall cycles on unseen workloads. Use a smaller sampled table. Keep controls matched before any further tuning. No independent novelty confirmation or unseen-workload replication yet.


---

# Mechanism assessment before results
Analyst assessment without performance, scores, or run identifiers. I supplied the credit rule, bounded queue, signature menu, threshold and rank switch. Search chooses a combination. No new algorithm was synthesized. Relative to Round 03, two signatures with the same marginal strength can now have opposite preferences against different opponents. Hash aliasing, censoring and order-dependent feedback can make this misleading. Two agreeing outcomes reach the threshold from zero, but collisions and prior outcomes preclude a statistical confidence interpretation.
Closest functional precedent is HALP (Song et al., NSDI 2023, https://www.usenix.org/system/files/nsdi23-song-zhenyu.pdf), ranking a heuristic shortlist using later references in video caching. SHiP (Wu et al., MICRO 2011) already learns reuse by signature. Parrot (Liu et al., ICML 2020, https://proceedings.mlr.press/v119/liu20f.html) learns from Belady oracle decisions. Here online local contests update an antisymmetric lookup gated by resident score margin. Relative to the existing MOSAIC learner and HALP I rate this 2/3, a testable combination. Substantial novelty remains unestablished. No independent human review. Neither mechanistic cosine nor reward determines this assessment.
