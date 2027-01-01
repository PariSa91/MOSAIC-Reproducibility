# MOSAIC continuation round 27 — residence-independent paired demand order
January 1, 2027. Full ChampSim, 282 completed invocations: 12 parity, 108 development, 162 later-phase confirmation. Exact old/new native/LRU/runner-block parity on two development traces. One core, 512 KiB LLC, no prefetchers. No model endpoint was called. Four matched eight-proposal search controllers with three seeds; no claim of LLM-invented policies. Source, catalogue, settings and selection plan frozen before measurement.

## Measured evaluation
Geometric mean of ROI instructions/cycles across nine matched cases: three runtime seeds on three new nonoverlapping phases of prior workload families. WRF [194M,197M), Streamcluster [203M,206M), Raytrace [144M,147M). These are not genuinely new workload families. The attempt to access an additional full trace returned HTTP 429. Every confirmation simulation used 400k warmup and 2.5M measured instructions. Total and demand (LOAD + RFO) hit rates are equal-weight means of individual measured rates.

| Policy | Geomean IPC | IPC change vs LRU | Total LLC hit rate | Demand LLC hit rate |
|---|---:|---:|---:|---:|
| LRU | 0.727971 | — | 26.564% | 0.661% |
| SHiP++ | 0.725632 | -0.321% | 17.724% | 0.789% |
| Hawkeye | 0.725810 | -0.297% | 17.866% | 0.808% |
| R26 native | 0.753789 | +3.547% | 18.939% | 0.602% |
| R26 highest catalogue ablation | 0.750432 | +3.086% | 19.381% | 0.610% |
| Cold fixed-probe (all MOSAIC / performance-only nominations) | 0.750434 | +3.086% | 19.380% | 0.609% |
| Runner fixed-probe | 0.750185 | +3.052% | 19.379% | 0.609% |
| Runner residence-independent order | 0.750185 | +3.052% | 19.379% | 0.609% |
| Cold residence-independent order | 0.750434 | +3.086% | 19.380% | 0.609% |

The inherited native policy improves +3.880% over SHiP++ and +3.855% over Hawkeye on these windows, despite lower total and demand hit rates than LRU. The selected cold fixed-probe policy achieves +3.418% and +3.393% over these stronger baselines, respectively, but is 0.445% below the inherited native; all three MOSAIC and all three performance-only seeds chose identical policies. Nearest and uniform each selected native in one seed and cold probe in two; their aggregate was +3.131%. This is a measured phase-specific positive result for inherited policy, not incremental gain from the new mechanism, independent confirmation on unseen families, or evidence of new mechanism novelty. The provisional milestone requires those additional conditions and is unmet.

Per-workload IPC change vs LRU (three seeds):
| Policy | Raytrace | Streamcluster | WRF |
|---|---:|---:|---:|
| R26 native | +2.507% | -0.160% | +8.480% |
| Selected cold fixed-probe | +2.466% | -0.082% | +6.997% |
| Runner residence-independent order | +2.368% | -0.082% | +6.993% |

## Matched mechanism ablations
Keeping two tag identities alive after retained eviction exposed 223 stale labels, making 236 usable labels versus 152 using original censoring (+55.3%). But this extended observer opened only 10,312 tickets versus 99,272 under original censoring, as long-lived pairs occupied slots (9,181 live at termination vs 5,279). In the otherwise identical extended observer with stale-label abstention, only 13 labels were used; accepting all 223 stale labels changed neither IPC nor total/demand hits. Both use 7,888 exact probes and 7,888 actual changes. Head-weighting, stale-weight discount, and pooled confidence also did not improve IPC. Cold comparison similarly reached 239 labels, including 224 stale, and tied cold fixed-probe IPC. Longer residence-independent observation trades label coverage against overlap and capacity; first-demand order after displacement is not a direct causal benefit. Full counters and per-seed ablations preserved. The order flags fit the inherited 24-byte record; logical ticket capacity 24 KiB, plus 18 bytes of pooled-controller state (8 signed context scores, 8 sample counts, global score and count), not separately measured RTL/area or power. The scanner observes tag accesses through the simulator LLC callback (not a speculative or future oracle). Exact legacy carry counters are separate from new stale counters.

## Next test
The biggest performance opportunity in this cohort is inherited native behavior, and forced interventions reduce the benefit. Before increasing complexity, test separately the inherited writeback-admission and lifetime-policy components using a frozen factorial+counter plan, plus a strictly passive ordinal-feedback controller that only intervenes under evidence. Use a sampled history or bounded tag-age eviction to prevent prolonged stale tickets monopolizing capacity; compare against a pure no-probe native and fixed-probe controls. Obtain new workload families if authorized source access permits, and keep predeclared windows regardless of results. No new manuscript section added: the feedback result repeats the earlier diagnosis that more labels are not enough, and validation of distinct performance novelty is missing. Structural tag cosine trajectories report every proposal including overlaps; they are not code embeddings or reconstruction of the v1 Figure 2 curve.

## Reproducibility
Source/configuration, exact commands, simulator and workload hashes, raw logs, complete parsed data, matched costs, frozen choices, similarity trajectories, and every invocation manifest are in this folder. See PLAN.md, REVIEW.md, REPRODUCE.md, full-logs/, run-manifest.jsonl, counters/, aggregate.csv, ablation.csv, selected-confirmation.csv, proposals.csv and menus.json. Historical Round 20 and Round 21 raw records separately backfilled, including unledgered interrupted logs; missing metadata not reconstructed. The private nested continuation archive preserves the entire preceding archive byte-for-byte and new trace windows and simulator binaries.
