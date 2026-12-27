# Automated MOSAIC search: Round 05

The original frozen plans, search histories, policy implementations, counters, source/input hashes, successful and unsuccessful runs, analysis and figures are included where retained.
Scripted parameter/grammar search, no new LLM calls. Menus, seeds, proposals and implementation record the search policy. 

## Download and inspect

[Complete public-safe records](round-05-records.zip). The ZIP preserves original relative paths; independently check every included file against [contents.csv](round-05-contents.csv). Selected plans and results are provided below where retained. Reuse the exact compiler/simulator configuration and input-source hashes in the plans, scripts and logs; acquire trace data independently under the source license. Original trace binaries, weights, executable binaries and third-party reference-source copies are excluded. Original upstream/source manifests can reference omitted dependencies. No missing prompts, model identity, results or measurements are reconstructed.

Included files: 201; potential secret/non-text exclusions: 0.


---

# MOSAIC round 05 — 2026-12-26
Question: can typed, dirty-aware stream protection reduce traffic without sacrificing demand reuse? A dirty victim causes a writeback; writeback-origin and dirty lines are not interchangeable. At a full set, retain the parent nomination except after 8 or 32 consecutive fills since a demand hit. Compare three actions: unfiltered newest line (round 04 fallback); newest clean line; newest clean line only when the parent nominated a dirty line. The adaptive choice additionally uses a bounded signed context preference updated from the first subsequent demand access to the nominated victim or its retained alternative, before the next fill. Context = incoming writeback vs other, and majority dirty vs not. On return of victim, penalize the action that evicted it; on demand reuse of retained alternative, reward that action. At most one ticket per set; censor unresolved tickets at next fill. Preference initially neutral; adaptive gate is used unless context score <0. No update for a writeback hit. Actual cache dirty mask from simulator, not an inferred PC. All mechanisms supplied; search selects combinations, not autonomous invention.
Frozen library: 3 parent MOSAIC seeds (Round04 primary nominees), thresholds 8/32, actions newest/clean/dirty-only, adaptive 0/1 for clean/dirty-only, plus unchanged parent. This is 33 candidates. Train each using full ChampSim on available original omnetpp and soplex windows, 100k warmup and 400k ROI; full IPC ratio to native LRU. Same binary/trace/execution budgets for all arms. For each seed 6021–6023, 25 sequential selections using same 5-candidate menus and initial fixed start (parent 0 no gate). Menus drawn from remaining unseen candidates per arm from a precomputed random permutation each step; fixed ridge model over one-hot categorical mechanisms + interaction, MOSAIC adds 0.10 * minimum Hamming distance to history, performance-only same without bonus, random first. Training score 0.5 mean + 0.5 min relative IPC. Earliest max selection. All catalog measurements kept, no access by controller before selection. Test all nominees on the original W2 and Athena panels (reused development data), and exact fixed-gate/no-adaptive ablations, LRU, SHiP++, Hawkeye, parent, previous stream fallback. Rerun LRU with typed shim to check parity, reuse already verified reference logs on identical windows. No claim of fresh confirmation. Report all observations including reversals and missing cases. Do not select on held-out outcomes.
Similarity: retain six-block screen of round04 and extend mechanism descriptors for new actions, context and credits; nearest fixed prior-art and expanded reference screen. Also report inherited parent-only score. Not source cosine nor independent human review; compare actual sequential scores, no manufactured trajectories. Milestone unchanged.


---

# MOSAIC Search Round 05 — 2026-12-26

**New experiment:** use true ChampSim dirty bits and request types to select a clean newest-inserted victim, conditioned on a stream of fills without a demand hit. The plain MRU-like fallback from round 04 is retained as a matched comparator. Optional demand-only paired feedback tracks whether the alternative was reused before another fill. All mechanisms were provided to a fixed grammar. Three controller arms (novelty-guided ridge, identical ridge without novelty, random) used three fixed menu seeds, 25 proposals each. Full ChampSim training on omnetpp and soplex, 100k warmup/400k ROI; 70 distinct training jobs completed. 225 evaluated search steps; all outcomes retained. All three MOSAIC chains nominate 11021123_300 (dirty-victim-only gate, 8 fills, no new adaptive credit); two of three performance-only chains and all three random chains choose the same configuration. This weakens any claim of search-specific benefit. The third control selects a different parent and a clean-newest rule. The selected training score ties another configuration at 1.024076 to displayed precision. No adaptive variant won.

88 distinct additional full simulator tests completed (11 policies × 8 workloads), with 24 identical-window reference simulations reused from the verified Round04 records. Native LRU and typed adapter match the requested ROI counts, hit counters and cycles exactly on eight evaluation and two training traces. All reused traces are development, no new independent workloads were obtained. Ratios are geometric means of measured retired-instruction/cycle IPC ratios across seeds and apps within suite, no panel pooling.

| Suite | vs LRU | vs SHiP++ | vs Hawkeye | vs matched performance-only | vs own ungated parent | vs matched newest fallback |
|---|---:|---:|---:|---:|---:|---:|
| SPEC W2 | +1.848% | +0.869% | +0.736% | −0.051% | +0.880% | +0.627% |
| Athena | +6.261% | +1.507% | +1.724% | +0.226% | +5.501% | +1.655% |

PageRankDelta dominates the Athena gain (+16.10% vs LRU; no demand hits for LRU or MOSAIC). DRAM writes fell from 14,094 to 9,663 and DBUS_CONGESTED count from 17,012 to 12,215; total LLC hits declined (17,781 to 6,912, all writeback hits). The selected gate improves the same nominated parent by 16.107% on this workload. This is traffic/timing evidence, not a discovery of demand reuse or a novelty effect. Fluidanimate and namd have no gain. SPEC total hit rate falls 15.46 pp (demand +0.032 pp); Athena total falls 9.76 pp (demand +0.107 pp). The previously evaluated stream fallback is weaker in both panels, but still obtains part of the gain. All per-app and seed records including adverse comparisons are in by-workload.csv and by-seed.csv.

Mechanism-feature cosine ranges 0.643–0.780 (raw max 0.779694); means MOSAIC 0.688626, control 0.689791, random 0.687852. No proposal reaches either threshold (>=0.78 imitation or <0.55 novelty). There is no evidence of periodic novelty crossings or crossover. Plot trajectories of every measured proposal in trajectories.pdf; not a match to v1's source cosine metric. No new LLM run; controller tests are local ridge vs random over supplied mechanisms.

Overhead: interface reads existing 16 dirty bits, request type and a saturating per-set fill streak; fixed selected gate scans at most 16 ways in an already full-set victim search. 6 streak bits per set (384 B if packed) plus up to 16-way comparator. Adaptive variant uses two line tags, a valid bit, direction and 2-bit context per set, four bounded signed preferences; with 48-bit line tags this is about 6.25 KiB plus streak (depends on physical address width). The C++ implementation's host object is 1,278,856 B including large previous-policy arrays; not a hardware area estimate. No latency/energy synthesis. Counter records include actual full-set operations (warmup + ROI), DRAM counts and completed IPC; note simulator stats do not capture queue occupancy or true stall attribution.

Milestone **not met**: improvement vs matched performance-only <0.5% in both panels, <2% vs LRU in SPEC W2, no confirmation on fresh workloads, and the gate is supplied, not autonomously invented. Do not promote to manuscript. Next: preregister fresh non-SPEC windows; match dirty-aware/LRU/clean-first controls and evaluate adaptive feedback separately with the same fixed base; add directional DRAM writeback traffic and read stalls; use multiple independent representations and independent mechanism review. Keep all prior data and schedules unchanged.


---

# Mechanism-only self-assessment
The supplied mechanism is a fill-streak-triggered choice of the most recently inserted clean line, optionally only when the parent nominee is dirty. The adaptive variant supplies a four-context bounded preference updated on first demand reuse of either evicted or retained alternative, with censoring at the next full-set fill. This is not independent invention. Search combines three pre-existing parent configurations, two thresholds, three supplied nomination rules and an optional supplied preference update.

Closest references:
* Yoo, Lee and Bahn, “LDF (less dirty first): dirtiness-aware cache replacement policy for PCM main memory”, Electronics Letters 2013, https://doi.org/10.1049/el.2013.1418. Prefer less dirty cache blocks jointly with reuse predictions. This is the clearest precedent for the clean preference; our specific combination with a streaming trigger and newest clean selection differs, but the underlying idea of dirty-aware selection is established.
* Beckmann et al., “Writeback-Aware Caching”, APOCS 2020, https://www.cs.cmu.edu/~beckmann/publications/papers/2020.apocs.writeback.pdf. Different objectives and cost-aware algorithm; reinforces that writeback cost is part of caching.
* Lee et al., “DRAM-Aware Last-Level Cache Writeback”, https://people.inf.ethz.ch/omutlu/pub/dram-aware-caches-TR-HPS-2010-002.pdf. Proactive writeback rather than victim selection, with the same motivation of write-caused interference.
* HALP (Song et al., NSDI 2023, https://www.usenix.org/system/files/nsdi23-song-zhenyu.pdf) and prior MOSAIC paired feedback use relative later reference evidence. The adaptation here changes the context and reward timing, not the general mechanism.

Rating based only on mechanism (0–3): fixed gate 1/3 (incremental composition), adaptive gate 2/3 (testable context-specific composition). Not a human blind-panel review; no performance values or novelty scores enter this assessment. A rate of censored tickets, aliasing and selection instability could make credit unreliable. The new score is a descriptive mechanism-feature cosine, not measured source embedding or a reviewer judgment.
