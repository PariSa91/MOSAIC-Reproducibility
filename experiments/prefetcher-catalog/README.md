# Prefetcher catalog

99 L1D data prefetchers written by a language model under six search procedures
(FunSearch-style, AlphaEvolve-style, GoT, MOSAIC V3, V4, V8), with the search kit, the
loops, all 450 proposals, the scores and the ChampSim runs behind the appendix
"Catalog of generated prefetchers".

| Folder / file | Content |
|---|---|
| `prefetchers/<search>/chain<k>/<id>_<file>.cc` | Source of each cataloged prefetcher (F001 to F099), as generated |
| `cards/F###.json` | Structured description of each entry: structures, decision steps, pseudocode, code with no effect, coding errors |
| `catalog_index.csv` | One row per entry: search, chain, step, operator, family, novelty, model metrics, ChampSim IPC on both traces, stride share |
| `kit/` | Protocol fixed before the first search call (`PROTOCOL_PREFETCH.md`), family list, interface (`inc/pf_api.h`), search evaluator (`harness_pf.cc`, `pfeval.py`), references, reviewer panel, calibration against ChampSim |
| `loops/baselines`, `loops/mosaic` | The search loops and the notes on porting them from the replacement study |
| `runs/<search>_r<k>/` | Log and code of every proposal of every chain, with panel scores (`*.panel.json`). Files `NNN_t.cc` are tuned variants; they are not part of the panel, the selection or the catalog |
| `ipc/` | ChampSim IPC of every run (`champsim_ipc_runs.csv`) and the scripts that produced it |
| `effect/` | Stride-share measurement (`stride_share.json`, `shim2.cc`, `run_attr2.py`), the two ablations of F046 and the IP-stride degree-12 control |
| `catalog/`, `prefetcher_catalog.tex` | Generator of the appendix and its LaTeX output |

## Setup
Search evaluator: timing model on 450.soplex-247B, 2M instructions warm-up, 6M measured. ChampSim: L1D prefetcher only,
48 KiB L1D, 512 KiB L2, 512 KiB LLC, same window. Controls: no prefetching, next-line, IP-stride (degree 3).
471.omnetpp-188B was seen by no search; it is a SPEC trace.

## Scope
One model, one search workload, three chains of 25 proposals per search. The panel scores the idea in the code.
The stride share is measured in the search evaluator. The 32 KiB state limit is a prompt constraint and is not measured.
The cards were written by a model from the source and audited for code that no request depends on.

## Results (ChampSim IPC change over IP-stride, median over the cataloged entries)
| Search | Proposals issuing prefetches (of 75) | Entries | soplex | omnetpp | Stride share of used prefetches (median) |
|---|---|---|---|---|---|
| FunSearch-style | 64 | 14 | +4.39% | -0.04% | 100% |
| AlphaEvolve-style | 49 | 14 | +3.10% | +0.71% | 98% |
| GoT | 50 | 14 | +2.81% | 0.00% | 100% |
| MOSAIC V3 | 50 | 20 | +4.33% | -0.15% | 100% |
| MOSAIC V4 | 17 | 17 | -14.57% | +0.46% | 50% |
| MOSAIC V8 | 46 | 20 | +0.77% | -0.14% | 99% |

Highest IPC on soplex: F046 (MOSAIC V3), +14.25%. With its context path removed the search evaluator reports the same
requests, and in ChampSim its stride path alone reaches +14.35%; its context path alone equals no prefetching.
Highest IPC on omnetpp: F085 (MOSAIC V8), +12.21%, at -0.63% on soplex. Eight entries are more than 1% above IP-stride
on both traces (F017, F018, F019, F020, F021, F024, F025, F092). The rank correlation between panel novelty and
ChampSim IPC over the 99 entries is 0.01.
