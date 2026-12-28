# Figure-by-figure reproducibility index

Each figure has a dedicated folder in [MOSAIC-Figure-Folders.zip](MOSAIC-Figure-Folders.zip), including its setup, available compact records, and exact paths in the full release archives. The index below distinguishes measurement records from historical plots with unavailable original records.

## Figure 01

**Reviewer overlap and four-workload transfer** — folder: `figures/01-v2-transfer-overlap/`

## Versions
V2

## Workloads
omnetpp (anchor); bzip2, hmmer, soplex, gobmk (four held-out targets); training uses anchor and three non-targets per fold.

## Configuration, measurement and selection
Single core, 512 KiB 16-way LLC, 64-byte lines, no prefetching. Three nominations per fold, chosen on window A replay; frozen for window D simulation (1M warmup / 5.9M measured instructions); 147 distinct cases, including 40 reverified cases. The adaptive reuse-aware rule is added to V2; original baselines are unmodified in plotted comparison, with matched-rule controls in the records. Reviewer overlap describes selected base policies before adaptive eviction.

## Reproduction
Recorded data and original plotting scripts in transfer bundle.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `transfer/plot_mosaic_figures.py`, `transfer/plot_mosaic_publication.py`, `transfer/MOSAIC-Trend-Study/core/results/native512.csv`, `transfer/MOSAIC-Trend-Study/v2/late_similarity.csv`, `transfer/MOSAIC-Trend-Study/follow/counters.csv`, `transfer/MOSAIC-Trend-Study/follow/paired.csv`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/plot_mosaic_figures.py` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/plot_mosaic_publication.py` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/MOSAIC-Trend-Study/core/results/native512.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/MOSAIC-Trend-Study/v2/late_similarity.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/MOSAIC-Trend-Study/follow/counters.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/MOSAIC-Trend-Study/follow/paired.csv` | Available in figure folder archive |

## Figure 02

**Six V1 runs; reviewer ratings and novelty-qualified selection** — folder: `figures/02-v1-novelty-selection/`

## Versions
V1

## Workloads
Search: omnetpp and soplex. Evaluation: lbm, mcf, milc, zeusmp, namd.

## Configuration, measurement and selection
Qwen2.5-Coder-0.5B seed 811; SmolLM2-135M seeds 811 and 982; six methods, 50 iterations, 36 runs, 1800 proposals. Evaluation 512 KiB, 16-way LLC, single core; 0.5M warmup, 4.4M measured instructions. Panel (a) median reviewer score per five-step block; panel (b) compare V1 novelty-qualified vs highest-training-hit nomination.

## Reproduction
Group expansion/MOSAIC-Enhanced-Results.csv by method and five-step block; apply median_rating < 2. Join qualified/summary.csv and validation/summary.csv on model, seed, workload, arm=MOSAIC; subtract vs_LRU_pct.

## Artifact source
[Enhanced experiment](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Enhanced-Code-and-Records.zip): `MOSAIC-Enhanced-Experiment/expansion/MOSAIC-Enhanced-Results.csv`, `MOSAIC-Enhanced-Experiment/expansion/qualified/selection.csv`, `MOSAIC-Enhanced-Experiment/expansion/qualified/summary.csv`, `MOSAIC-Enhanced-Experiment/expansion/validation/summary.csv` (compare MOSAIC rows by model, seed and workload); [feedback ablation](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Feedback-Code-and-Records.zip)

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Enhanced-Code-and-Records.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Enhanced-Code-and-Records.zip) | `MOSAIC-Enhanced-Experiment/expansion/MOSAIC-Enhanced-Results.csv` | Available in figure folder archive |
| [MOSAIC-Enhanced-Code-and-Records.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Enhanced-Code-and-Records.zip) | `MOSAIC-Enhanced-Experiment/expansion/qualified/selection.csv` | Available in figure folder archive |
| [MOSAIC-Enhanced-Code-and-Records.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Enhanced-Code-and-Records.zip) | `MOSAIC-Enhanced-Experiment/expansion/qualified/summary.csv` | Available in figure folder archive |
| [MOSAIC-Enhanced-Code-and-Records.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Enhanced-Code-and-Records.zip) | `MOSAIC-Enhanced-Experiment/expansion/validation/summary.csv` | Available in figure folder archive |

## Figure 03

**[Ablation Study of MOSAIC Search and Eviction Mechanisms](artifacts/03-v1-hit-rate-trajectory-results.md)** — folder: `figures/03-v1-hit-rate-trajectory/`

## Versions
V1

## Workloads
471.omnetpp-188B, frozen stream with 33,662 LLC requests.

## Configuration, measurement and selection
Five MOSAIC variants and two baselines each use six paired seeds and 275 evaluations, including the initial policy. The fixed stream comes from a 512 KiB LRU cache. Total hits include loads, requests for ownership and writebacks. The suffix **-L** enables a tunable eviction lease. The original run identifiers are preserved in the [label key](artifacts/03-v1-hit-rate-trajectory-results.md#search-rules).

## Reproduction
Run `python3 artifacts/03--records--versions--trajectory--plot.py` from the repository root. Alternatively, extract the [Figure 3 package](artifacts/03-v1-hit-rate-trajectory.zip) and run `python3 records/versions/trajectory/plot.py` from the folder containing its README. These scripts apply the manuscript labels to the recorded measurements. The earlier release preserves the original labels.

## Artifact source
[Earlier experiments](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Earlier-Experiments.zip): `versions/trajectory/measurements.csv`, `versions/trajectory/summary.csv`, `versions/trajectory/plot.py`, `versions/trajectory/search.py`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Earlier-Experiments.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Earlier-Experiments.zip) | `versions/trajectory/measurements.csv` | Available in figure folder archive |
| [MOSAIC-Earlier-Experiments.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Earlier-Experiments.zip) | `versions/trajectory/summary.csv` | Available in figure folder archive |
| [MOSAIC-Earlier-Experiments.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Earlier-Experiments.zip) | `versions/trajectory/plot.py` | Updated plotting script in the figure folder archive |
| [MOSAIC-Earlier-Experiments.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Earlier-Experiments.zip) | `versions/trajectory/search.py` | Available in figure folder archive |

## Figure 04

**Four held-out SPEC workload hit rates** — folder: `figures/04-v2-four-fold-transfer/`

## Versions
V2

## Workloads
omnetpp (anchor); bzip2, hmmer, soplex, gobmk (four held-out targets); training uses anchor and three non-targets per fold.

## Configuration, measurement and selection
Single core, 512 KiB 16-way LLC, 64-byte lines, no prefetching. Three nominations per fold, chosen on window A replay; frozen for window D simulation (1M warmup / 5.9M measured instructions); 147 distinct cases, including 40 reverified cases. The adaptive reuse-aware rule is added to V2; original baselines are unmodified in plotted comparison, with matched-rule controls in the records.

## Reproduction
Same transfer data as Figure 1; chart uses per-target means rather than a single held-out mean.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): same transfer plotting scripts and counter records as Figure 1


| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/plot_mosaic_figures.py` | Extract from archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/plot_mosaic_publication.py` | Extract from archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/MOSAIC-Trend-Study/core/results/native512.csv` | Extract from archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/MOSAIC-Trend-Study/v2/late_similarity.csv` | Extract from archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/MOSAIC-Trend-Study/follow/counters.csv` | Extract from archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `transfer/MOSAIC-Trend-Study/follow/paired.csv` | Extract from archive |

## Figure 05

**V2 idea-overlap trajectories, 25 iterations** — folder: `figures/05-v0-v2-idea-overlap/`

## Versions
V0, V2

## Workloads
Search omnetpp only; selected IPC checks omnetpp, mcf, soplex, bzip2.

## Configuration, measurement and selection
3 runs per method × 25 iterations; reviewer ratings of the code, overlap with LRU/SHiP++/Hawkeye and nearest published policy; full ChampSim selected checks 2 MiB 16-way LLC, no prefetcher, single core, 2M warmup, 8M measured instructions.

## Reproduction
Extract V3/V4 archive; run repro/plot.py with its original recorded scores.

## Artifact source
[V3/V4 non-SPEC archive](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip): `repro/out/scores.csv`, `repro/plot.py`, `repro/out/figure2_measured.pdf`; original audit report `repro/out/mosaic_figure2_report.md`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/out/scores.csv` | Available in figure folder archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/plot.py` | Available in figure folder archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/out/figure2_measured.pdf` | Available in figure folder archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/out/mosaic_figure2_report.md` | Available in figure folder archive |

## Figure 06

**V3/V4 reviewer overlap and non-SPEC risk** — folder: `figures/06-v3-v4-nonspec/`

## Versions
V3, V4

## Workloads
Search: soplex alone or soplex + omnetpp. Evaluation: 43 trace windows listed in workloads.csv.

## Configuration, measurement and selection
CRC-2 single core, 2 MiB LLC, no prefetching, 20M warmup, up to 80M measured instructions. Three chains × 25 proposals; exclude <32768 LRU misses or <20M measured instructions (8 of 51). Overlap assessed independently; tail risk from LLC replay counts.

## Reproduction
From extracted repro directory run HS=ns python held/allprop.py t1 and HS=ns python held/allprop.py t2; compare their generated JSONs with the archive. Run python reproduce.py in this folder to render the verified overlap and loss proportions.

## Artifact source
[MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip); complete replay records and reviewer aggregates.

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/held/allprop.py` | Available in figure folder archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/held/load.py` | Available in figure folder archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/out2/allprop_t1_ns.json` | Available in figure folder archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/out2/allprop_t2_ns.json` | Available in figure folder archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/out2/fig_t1_ns.json` | Available in figure folder archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/out2/fig_t2_ns.json` | Available in figure folder archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/held/ns_all_a.jsonl.gz` | Extract from archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/held/ns_all_b.jsonl.gz` | Extract from archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/held/ns_all_c.jsonl.gz` | Extract from archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/held/ns_sel_a.jsonl.gz` | Extract from archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/held/ns_sel_b.jsonl.gz` | Extract from archive |
| [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip) | `repro/held/ns_sel_c.jsonl.gz` | Extract from archive |

Data (in figure folder) · Plot script (in figure folder) · Reproduced plot (in figure folder)

Reviewer overlap input (in figure folder) · Workload IDs (in figure folder)

## Figure 07

**Seven controller configurations** — folder: `figures/07-fixed-grammar-controller/`

## Versions
V1

## Workloads
Search: omnetpp and soplex. Full-simulator checks: lbm, mcf, milc.

## Configuration, measurement and selection
Three seeds; 24 proposals per seed after the initial policy; 16 candidates per proposal; eight-field grammar; replay fitness = equal-weight mean and minimum of demand-hit ratios to the initial policy on omnetpp and soplex. Freeze earliest maximum-fitness nomination. Full checks: 66 distinct runs, 512 KiB, 16-way LLC, single core, prefetcher disabled, 200k warmup and 2.2M measured.

## Reproduction
Use recorded trajectories.csv and proposals.csv; replacement-r04/analyze.py is original analysis.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `replacement-r04/trajectories.csv`, `replacement-r04/proposals.csv`, `replacement-r04/replacement-trajectories.pdf`, `replacement-r04/all-counters.csv`, `replacement-r04/analyze.py`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/trajectories.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/proposals.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/replacement-trajectories.pdf` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/all-counters.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/analyze.py` | Available in figure folder archive |

## Figure 08

**Ten-program full ChampSim comparison** — folder: `figures/08-ten-workload-controller/`

## Versions
V1

## Workloads
omnetpp, soplex, bzip2, gobmk, hmmer, lbm, mcf, milc, namd, zeusmp

## Configuration, measurement and selection
Three seeds; 24 proposals per seed after the initial policy; 16 candidates per proposal; eight-field grammar; replay fitness = equal-weight mean and minimum of demand-hit ratios to the initial policy on omnetpp and soplex. Freeze earliest maximum-fitness nomination. Single core, 512 KiB 16-way LLC, no prefetching; 100k warmup / 850k measured instructions. All 19 distinct fixed nominees and three references on ten programs (220 simulations); matched LRU, SHiP++, Hawkeye and controller arms.

## Reproduction
Use replacement-r05/paired.csv and replacement-counters.csv with original analyze.py.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `replacement-r05/paired.csv`, `replacement-r05/replacement-counters.csv`, `replacement-r05/summary.csv`, `replacement-r05/ten-workloads.pdf`, `replacement-r05/analyze.py`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/paired.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/replacement-counters.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/summary.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/ten-workloads.pdf` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/analyze.py` | Available in figure folder archive |

## Figure 09

**Seven/three catalogue selection** — folder: `figures/09-catalogue-selection/`

## Versions
V1

## Workloads
omnetpp, soplex, bzip2, gobmk, hmmer, lbm, mcf, milc, namd, zeusmp; test groups {bzip2, mcf, zeusmp}, {gobmk, lbm, milc}, {hmmer, namd, soplex}.

## Configuration, measurement and selection
Single core, 512 KiB 16-way LLC, no prefetching; 100k warmup / 850k measured instructions. All 19 distinct fixed nominees and three references on ten programs (220 simulations); matched LRU, SHiP++, Hawkeye and controller arms. Select highest geometric-mean IPC on complementary seven workloads among three nominated programs per controller, ties lower seed; retrospective catalogue choice.

## Reproduction
Use replacement-r05/folds.csv and original analyze.py; compute frozen selection and evaluation means.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `replacement-r05/folds.csv`, `replacement-r05/folds.pdf`, `replacement-r05/analyze.py`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/folds.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/folds.pdf` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/analyze.py` | Available in figure folder archive |

## Figure 10

**Replay crossover comparison** — folder: `figures/10-mechanism-crossover/`

## Versions
V1

## Workloads
omnetpp and soplex replay streams.

## Configuration, measurement and selection
Three seeds; 24 proposals per seed after the initial policy; 16 candidates per proposal; eight-field grammar; replay fitness = equal-weight mean and minimum of demand-hit ratios to the initial policy on omnetpp and soplex. Freeze earliest maximum-fitness nomination. Three chains × 17 prefixes × four masks (204 attempted combinations per strategy); 179 and 193 legal children respectively; illegal combos not scored.

## Reproduction
Use replacement-r05/cross-counts.csv and cross-summary.csv; replay_followup.py preserves procedure.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `replacement-r05/cross-counts.csv`, `replacement-r05/cross-summary.csv`, `replacement-r05/cross-records.jsonl`, `replacement-r05/replay_followup.py`, `replacement-r05/crossover.pdf`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/cross-counts.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/cross-summary.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/cross-records.jsonl` | Extract from archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/replay_followup.py` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/crossover.pdf` | Available in figure folder archive |

## Figure 11

**Operation-count and replay-fitness limits** — folder: `figures/11-operation-caps/`

## Versions
V1

## Workloads
omnetpp and soplex replay streams.

## Configuration, measurement and selection
72 frozen menus (three chains × 24); caps (32,4), (16,3), (4,1), (0,0) for records, representatives; compare only matched eligible menus. Replay results and operation counts, not hardware power/area.

## Reproduction
Use replacement-r05/budget-paired.csv and budget-summary.csv; replay_followup.py preserves procedure.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `replacement-r05/budget-paired.csv`, `replacement-r05/budget-summary.csv`, `replacement-r05/budget-records.jsonl`, `replacement-r05/cost-constraints.pdf`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/budget-paired.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/budget-summary.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/budget-records.jsonl` | Extract from archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/cost-constraints.pdf` | Available in figure folder archive |

## Figure 12

**V5/V6 full ChampSim IPC** — folder: `figures/12-v5-v6-ipc/`

## Versions
V5, V6

## Workloads
Search: omnetpp and soplex. SPEC evaluation: lbm, mcf, milc, zeusmp, namd. Athena: Ligra CF, PageRankDelta, PARSEC fluidanimate.

## Configuration, measurement and selection
Three fixed seeds 5021–5023; 47 proposals per arm, 16 shared candidates per step, 564 total proposals. 512 KiB 16-way LLC, no prefetcher, one core; SPEC offset 18M, warmup 200k / measure 2.2M; Athena offset 10M, warmup 100k / measure 1.1M. 184 primary + 40 streaming + 32 isolation runs. V6 is exploratory (32 consecutive fills without a hit triggers evict-most-recently-inserted).

## Reproduction
Use round04/counters.csv, follow/counters.csv, isolate/counters.csv; archived ratio and summary tables. Run python reproduce.py from this folder to re-render both panels; original round04 analysis.py and follow/isolate stats.py give the full log-processing procedure.

## Artifact source
[MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip); all primary, streaming and isolation measurements.

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/PLAN.md` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/RESULTS.md` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/job-plan.json` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/selected.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/counters.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/summary.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/ratios.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/by-workload.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/by-seed.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/follow/counters.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/follow/summary.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/follow/ratios.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/isolate/counters.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/isolate/ratios.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/isolate/summary.csv` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/follow/stats.py` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/isolate/stats.py` | Available in figure folder archive |
| [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip) | `round04/analysis.py` | Available in figure folder archive |

Data (in figure folder) · Plot script (in figure folder) · Reproduced plot (in figure folder)

## Figure 13

**Archived policy-evaluation IPC and hit-rate pairs** — folder: `figures/13-archived-ipc-hit-rate/`

## Versions
V0

## Workloads
27 workloads; figure archive aggregate does not identify names at observation level.

## Configuration, measurement and selection
160 complete policy evaluations and one failed compilation. Arithmetic mean per policy. Original per-workload logs for this precise series not recovered in release.

## Reproduction
Plot archived-paired-ipc-hit-rate.csv; no claim of full simulation reproducibility.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `archived-paired-ipc-hit-rate.csv`. Recovered archive-level values; underlying per-workload logs for these exact evaluations are not available in this release.

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `archived-paired-ipc-hit-rate.csv` | Available in figure folder archive |

## Figure 14

**Controller sampling and compiler recovery** — folder: `figures/14-controller-compiler-recovery/`

## Versions
V1, V2

## Workloads
Left: omnetpp and soplex replay; right: source compilation, no workload needed.

## Configuration, measurement and selection
Three seeds; 24 proposals per seed after the initial policy; 16 candidates per proposal; eight-field grammar; replay fitness = equal-weight mean and minimum of demand-hit ratios to the initial policy on omnetpp and soplex. Freeze earliest maximum-fitness nomination. Left: greedy and softmax 0.025/0.10. Right: 17 initial and 17 first-retry sources, CRC2 harness g++ -O2 -std=c++11; paired conditional sample.

## Reproduction
Rank proposals from replacement-r04/proposals.csv and count status in compile/results.csv.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `replacement-r04/proposals.csv`, `replacement-r04/compile/results.csv`, `replacement-r05/sensitivity-compile.pdf`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/proposals.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/compile/results.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/sensitivity-compile.pdf` | Available in figure folder archive |

## Figure 15

**Historical component-family heatmap** — folder: `figures/15-historical-component-heatmap/`

## Versions
V0

## Workloads
Nine of the ten feature-analysis workloads; zeusmp lacks annotations; exact matrix and original setting manifest unavailable.

## Configuration, measurement and selection
Historical 21-family component analysis. No raw matrix recovered.

## Reproduction
Not fully reproducible from these artifacts.

## Artifact source
Underlying 21-by-9 measurement matrix not recovered. No raw-data link asserted.

## Figure 16

**Five-window prefetch transfer** — folder: `figures/16-five-workload-prefetch/`

## Versions
V0

## Workloads
Search omnetpp and soplex; evaluation lbm, mcf, milc, zeusmp, namd.

## Configuration, measurement and selection
Single core, LRU, 512 KiB LLC, no L2 prefetcher; 256-entry PC-stride table; tune degree 1/2/4, confidence 1/2/3 on 100k warmup / 850k measured. Frozen degree=4, confidence=1; evaluation 200k warmup / 2.2M measured.

## Reproduction
Use replacement-r04/prefetch-summary.csv and counter/log records; original analyze.py.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `replacement-r04/prefetch-summary.csv`, `replacement-r04/prefetch-training-summary.csv`, `replacement-r04/prefetch-eval-records.jsonl`, `replacement-r04/all-counters.csv`, `replacement-r04/prefetch-transfer.pdf`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/prefetch-summary.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/prefetch-training-summary.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/prefetch-eval-records.jsonl` | Extract from archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/all-counters.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r04/prefetch-transfer.pdf` | Available in figure folder archive |

## Figure 17

**Next-line and PC-stride prefetch IPC** — folder: `figures/17-ten-workload-prefetch/`

## Versions
V0

## Workloads
omnetpp, soplex, bzip2, gobmk, hmmer, lbm, mcf, milc, namd, zeusmp

## Configuration, measurement and selection
Same frozen stride configuration as Figure 16; 30 ChampSim cases, native LRU, L2 prefetch disabled, 100k warmup / 850k measured. Compare no-prefetch and next-line.

## Reproduction
Use replacement-r05/prefetch.py and prefetch-counters.csv, prefetch-gains.csv.

## Artifact source
[Prior artifact](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip): `replacement-r05/prefetch-counters.csv`, `replacement-r05/prefetch-gains.csv`, `replacement-r05/prefetch.py`, `replacement-r05/prefetch.pdf`

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/prefetch-counters.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/prefetch-gains.csv` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/prefetch.py` | Available in figure folder archive |
| [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip) | `replacement-r05/prefetch.pdf` | Available in figure folder archive |

## Figure 18

**Historical prefetcher objective specialisation** — folder: `figures/18-historical-prefetch-objectives/`

## Versions
V0

## Workloads
Historical prefetch objective runs; exact workload list for each panel not recovered.

## Configuration, measurement and selection
Common BertiGO seed, three reward metrics (miss latency, MPKI, useful-prefetch density); historical archived plot.

## Reproduction
Original plots restored; pointwise simulator logs not recovered.

## Artifact source
Original archived plots; per-iteration source measurements not recovered in the available artifacts.

## Figure 19

**Historical reward-objective searches** — folder: `figures/19-historical-replacement-objectives/`

## Versions
V0

## Workloads
Total-hit and IPC runs: astar, lbm, mcf, milc, omnetpp, one SimPoint each. Load and RFO exact workload lists not recovered.

## Configuration, measurement and selection
Four reward signals; archival run plots; total-hit partial provenance check only, five omitted low observations explicitly described in caption.

## Reproduction
Partial provenance table; other per-iteration logs not recovered.

## Artifact source
[Earlier experiments](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Earlier-Experiments.zip): `versions/provenance/hit-rate-check.csv` is a partial provenance cross-check of the total-hit experiment, not a complete point-by-point reproduction of the four panels. Other panels' raw logs not recovered.

| Archive | Exact member path | Local copy |
|---|---|---|
| [MOSAIC-Earlier-Experiments.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Earlier-Experiments.zip) | `versions/provenance/hit-rate-check.csv` | Available in figure folder archive |

## Figure 20

**Lineage-tree schematic** — folder: `figures/20-lineage-schematic/`

## Versions
V0

## Workloads
Not applicable (schematic).

## Configuration, measurement and selection
Illustration of seed-pool tree topology; no observed numeric dataset.

## Reproduction
No measurements to reproduce.

## Artifact source
Conceptual diagram, not a measured dataset.

## Figure 21

**Historical sensitivity plots** — folder: `figures/21-historical-sensitivity/`

## Versions
V0

## Workloads
Original sensitivity experiment; workload-level records/configuration not recovered.

## Configuration, measurement and selection
Original archived plots for language model, sampling temperature, top-2/5/10 refinements; 50 iterations for panel c.

## Reproduction
Original image retained; per-point simulation logs not recovered.

## Artifact source
Original archived plots; underlying observation-level logs not recovered in the available artifacts.

## Figure 22

**Prompt refinement schematic** — folder: `figures/22-refinement-schematic/`

## Versions
V0

## Workloads
Schematic with two archived best IPC values over 27 workloads; exact workload manifest for the series not recovered.

## Configuration, measurement and selection
34 and 38 recorded evaluations, harmonic-mean IPC best values; tree drawings conceptual.

## Reproduction
No run-level logs for these exact two summary values recovered; do not infer trajectory from schematic.

## Artifact source
Conceptual diagram, not a measured dataset.
