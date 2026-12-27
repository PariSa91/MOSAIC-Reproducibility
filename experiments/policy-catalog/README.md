# Catalog of generated replacement policies

This folder holds the 100 policies documented in the appendix "Catalog of generated policies": the generated C++ source of each policy, a structured description of what the source does, and the measurements reported with it.

## Contents

- `policies/<search>/chain<k>/P###_<step>.cc`: the source as produced by the search, unmodified. It compiles against the CRC-2 replacement interface (`experiments/V3/soplex-only/champsim_crc2.h`).
- `cards/P###.json`: the description used to draw the diagram and pseudocode of each policy (state structures, update rules, victim rule, declared state, state with no effect, coding errors). Each card was written from the source, not from the name the model gave the policy.
- `catalog_index.csv`: one row per policy with search, operator, chain, step, novelty, hit rates, IPC where measured, and paths.
- `gen.py`: builds the appendix (`policy_catalog.tex`) from the cards and the index.

## Search labels

| Folder | Search | Label in the experiment records |
| --- | --- | --- |
| `funsearch_style` | FunSearch-style top-k program search | `topk` |
| `alphaevolve_style` | AlphaEvolve-style replay | `replay` |
| `got` | Graph of Thoughts | `got` |
| `mosaic_v3` | MOSAIC V3 | `v3_n3` |
| `mosaic_v4` | MOSAIC V4 (hybrid) | `v4_h` |
| `mosaic_v8` | MOSAIC V8 (demand-aware hybrid) | `v5_h` (called V5 in the experiment report) |

## Selection

Within each search, proposals of chains 6 to 8 on soplex are ranked by the reviewer panel's novelty rating and then by demand hit-rate gain. The top 14 are taken from each baseline search, 20 from V3, 18 from V4 and 20 from V8. P100 is included by hand in place of the twentieth-ranked V8 policy.

## Measurements

- Novelty: mean rating of the frozen reviewer panel (1 to 4) on the source.
- Hit rates: LLC stream of 450.soplex-247B used by the search; LRU is 46.35% total and 25.11% demand.
- IPC: ChampSim CRC-2 configuration 1, one core, 2 MiB LLC, no prefetcher, 20M warm-up and 80M measured instructions on 450.soplex-247B, relative to LRU measured in the same setup. An empty IPC field means the policy was not simulated.
- Declared state: bits the source declares for the 2 MiB cache. It is not a synthesized cost.

Trace source: https://zenodo.org/records/10959705
