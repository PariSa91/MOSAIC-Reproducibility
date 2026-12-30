# MOSAIC: reproducibility

> [!IMPORTANT]
> **Correction notice — December 28, 2026 (arXiv:2611.31733v1).**
>
> Plotting errors introduced numerical values not obtained from experimental measurements in Figure 2 and panels (a) and (c) of Figure 20 and added random scatter in Figures 17 and 18. These figure numbers refer to v1. The revised manuscript replaces the affected plots with measured evaluations and experimental-report plots and withdraws numerical comparisons that could not be verified.
>
> [Read the full correction notice and reproducibility details](CORRECTION.md).

**[Automated study register](automated-studies/README.md):** Chronological MOSAIC studies through Round 17, plus the newer prefetch, controller and gem5 studies. The register links the protocols, retained source, configurations, counters, unsuccessful runs and SHA-256 inventories.

This reproducibility release covers the updated MOSAIC manuscript's 22 figures and the V7 IPC table. It preserves the experiment records and source code, including unsuccessful outcomes and guard/selection controls. All local paths below are relative to the extracted repository root.

## Baseline-first gem5 search

[Study folder](automated-studies/gem5-baseline-first-search-2026-12-29/) · [Results](automated-studies/gem5-baseline-first-search-2026-12-29/RESULTS.md) · [Controller mapping](automated-studies/gem5-baseline-first-search-2026-12-29/CONTROLLERS.md)

Existing prefetchers, branch prediction and replacement form the starting stack. In eight held-out workload/seed pairs, the best adaptive nominee gained 0.446% IPC over that stack. The fixed near-distance control gained 0.466%. This pilot supports no MOSAIC search win over the fixed control. The folder contains all 51 search histories and the native gem5 measurements.

## MOSAIC V7 timing study

[Experiment folder (source, frozen plans, workloads and complete records)](figures/v7-round07-ipc). The V7 archive includes 504 full ChampSim runs, matched controls, all seven additional windows, unsuccessful ablations, and the iteration trajectories. Follow its README to validate the logs and rebuild the simulator using the listed trace sources. Table results: +2.808% geometric-mean IPC over LRU, +1.511% over the archived SHiP++ port, +1.143% over the archived Hawkeye port, and a tie with the matched performance-only search on those seven windows.

## Quick start

1. Download or clone the repository. Download [MOSAIC-Figure-Folders.zip](MOSAIC-Figure-Folders.zip) and extract it at the repository root. Download all six [release assets](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/tag/artifacts-2026-12-26) into the extracted `artifacts/` directory. Use Python 3.10+ with NumPy, pandas and Matplotlib; full-simulator rebuilds additionally require the ChampSim toolchain and the matching trace inputs. Use the original experiment README and frozen plans for exact build commands.
2. Verify archive integrity: `python scripts/verify_release.py`.
3. Find the desired experiment in the [figure index](FIGURE-INDEX.md). Each figure folder contains **SETUP.md** (version, workload IDs where recovered, trace windows, cache configuration, trial counts, selection and metrics), **README.md** (procedure and exact archive member paths), and compact available records. The same setup descriptions are browsable online in the figure index.
4. Run `python scripts/extract_artifacts.py` to extract the source and full record archives under `extracted/`. Do not merge unrelated experiments' trees. Read the original plans and record files in the precise paths in each figure README.
5. For the completed non-SPEC V3/V4 evaluation, in the extracted `extracted/MOSAIC-V3-V4-NonSPEC/repro/` directory run `HS=ns python held/allprop.py t1` and `HS=ns python held/allprop.py t2`; compare outputs with the saved aggregate JSONs. Then run `python figures/06-v3-v4-nonspec/reproduce.py` from this repository root to regenerate the plotted measured summary. For Figure 12, run `python figures/12-v5-v6-ipc/reproduce.py`. Other figure-specific procedures and source paths are documented in each folder; historical raw-data gaps are not represented as reproducible full experiments.
6. To rerun full ChampSim, retrieve the exact permitted trace files from the sources cited in the relevant experiment, configure the frozen cache size/associativity, core count and prefetch settings, use the recorded seeds, nomination plan and instruction windows, and inspect the saved commands/logs before execution. Compute IPC from retired instructions divided by cycles. Total LLC hit rates include writebacks; they are not IPC. Guarded and unguarded variants must remain distinct.

## Table experiments

- [V1 voting and feedback](tables/v1-voting)
- [V2 final selection and measured-IPC reranking](tables/v2-selection-rerank)
- [V3/V4 matched SPEC guard comparison](tables/v3-v4-spec-guard)
- [V7 full-simulator IPC comparison](figures/v7-round07-ipc)

Additional table records are linked from their corresponding figure result pages.

## MOSAIC versions

- [V0](VERSIONS.md#mosaic-v0): Summary memory and embedding-based crossover; historical experiments and V0 baseline in V2.
- [V1](VERSIONS.md#mosaic-v1): Fixed mechanism grammar, novelty-ranked edits and paired feedback. Controller and catalogue experiments are V1-derived studies, not extra independent versions.
- [V2](VERSIONS.md#mosaic-v2): Reviewer-guided idea selection and adaptive reuse-aware eviction transfer experiment.
- [V3](VERSIONS.md#mosaic-v3): Phase-aware search with LRU guard; both search configurations and guard ablation.
- [V4](VERSIONS.md#mosaic-v4): Hybrid of V3 with GoT-style generation/refinement/aggregation, differential edits, program grid and staged screening.
- [V5](VERSIONS.md#mosaic-v5): Fixed-grammar opponent-specific credit assignment. Three seeds; primary ChampSim evaluations.
- [V6](VERSIONS.md#mosaic-v6): V5 with supplied streaming eviction fallback. Exploratory post-primary evaluation, with matched controls.


- [V7](figures/v7-round07-ipc): Delayed eviction feedback and write-queue-aware victim selection; four matched controllers, three seeds, and a frozen full-simulator evaluation.

## Download the code and data

- [MOSAIC-Earlier-Experiments.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Earlier-Experiments.zip)
- [MOSAIC-Enhanced-Code-and-Records.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Enhanced-Code-and-Records.zip)
- [MOSAIC-Feedback-Code-and-Records.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Feedback-Code-and-Records.zip)
- [MOSAIC-Opponent-Feedback-Round04.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Opponent-Feedback-Round04.zip)
- [MOSAIC-Prior-Artifact.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-Prior-Artifact.zip)
- [MOSAIC-V3-V4-NonSPEC.zip](https://github.com/PariSa91/MOSAIC-Reproducibility/releases/download/artifacts-2026-12-26/MOSAIC-V3-V4-NonSPEC.zip)

## Data and scope

The archive assets retain original relative paths and licensing notices. Restricted trace binaries, private drafts, model weights and compiled executables are not distributed. Trace sources include the [CRC-2 SPEC CPU2006 archive](https://zenodo.org/records/10959705) and [Athena-Workloads](https://zenodo.org/records/17850673). No claim is made that every historical figure has recovered raw logs; see the figure-specific evidence notes. V5/V6 and V3/V4 evaluate different simulator configurations and should not be combined into a single matched benchmark ranking.

[Figure and artifact index](FIGURE-INDEX.md)
