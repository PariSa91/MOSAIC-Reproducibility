# MOSAIC V8 — cross-workload IPC
The demand-aware hybrid is called V5 in the originating experiment report and V8 in the MOSAIC manuscript. These are **reported ChampSim aggregate results**, not synthetic measurements. The relevant verbatim numerical records from report v12 (December 27, 2026) are in `source-reported-tables.md`. `ipc-transfer.csv` contains all 46 V8 IPC outcomes (three soplex chains x four workloads x three deployment modes; lean variant x four workloads x two modes; one omnetpp-only policy x two modes) plus 20 comparison records. Values are percentage changes relative to LRU, rounded as in the report; geometric means are computed from these rounded changes, so small rounding differences can arise. No missing values are imputed.

## Workloads and configuration
- CRC2 configuration 1, single core, 2 MiB LLC, no prefetcher, 20M warm-up and 80M measured instructions.
- SPEC CPU2006 trace archive: https://zenodo.org/records/10959705 . Exact workload trace names are included in the CSV.
- Three 25-proposal chains per search workload; 98–100 model calls per V8 chain, versus 25 for each baseline-search chain. One selected policy per chain. V8 extends V4 by scoring demand hits in the objective and fallback controller. The LRU and SHiP++ fallback modes are distinguished from unguarded policies.
- The lean V8 variant is an exploratory trade-off selected after observing the simplification outcomes (none of the ten rewrites met the frozen training-score tolerance). The four-workload comparison includes the search workload and was not prespecified. The other three workloads were not used by the soplex searches.
- The AlphaEvolve-style chain 8 leader was selected by highest search score, not highest full-simulator IPC. Chain 7 is shown separately; its hardware cost row is in `alphaevolve-chain7-hardware.csv`. Official SHiP++ and Hawkeye use their published sources; Hawkeye's four values are from the official-source ten-workload report using the same reported configuration.
- This folder reproduces the plotted numbers and calculation, not the original full simulation. Selected C++ policies, run logs, exact trace windows, seeds, simulator configuration files, reviewer records, and HARCOM ports were not supplied with the available aggregate report. No restricted trace binaries are included. Refer to the parent folder for the earlier signature comparison.

## Reproduce the figure
Python 3 with numpy and matplotlib:
```sh
python build_data.py
python plot_transfer.py
```
This reads the source extract, creates the CSV, and writes PDF, SVG, and PNG figures. All plotted values come from the reported measurements; there is no interpolation or random scatter. The geometric mean is the fourth root of the product of the four IPC ratios, minus one, expressed as a percentage.
