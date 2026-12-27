# MOSAIC V3: hardware-cost and novelty signature

The original eight-panel chart is included unchanged. The accompanying CSV transcribes the completed experiment report's summary table (December 27, 2026); it is not raw simulator output.

## Workload and configuration

- SPEC CPU2006 450.soplex-247B, https://zenodo.org/records/10959705. ChampSim CRC2 configuration 1: single core, 2 MiB LLC, no prefetcher, 20M warm-up and 80M simulated instructions.
- One highest-search-score selected policy per method from three soplex-only chains, 25 proposals per chain. Official SHiP++ and Hawkeye: https://crc2.ece.tamu.edu/?page_id=53.
- HARCOM cost model: https://github.com/AmpereComputing/cbp-ng; report https://inria.hal.science/hal-05457441v1. The experiment report records twelve port checks against original victim decisions on the 6,129,000-access soplex stream.
- Power is estimated from energy/access times 67.2M LLC accesses/s (LRU at an assumed 4 GHz) plus static power. Area axis is transistor count; latency is victim selection. Axes are normalized to the best plotted value; costs inverted; IPC/total hit rate are gains over LRU. Novelty is a blinded reviewer-panel score, with the guard omitted from review; efficiency is IPC gain per 100 model calls (V3 midpoint of 62–70 inferred calls).
- V3 and hybrid include LRU fallback state (16 KiB), others are unguarded. Official Hawkeye is costed as written, including full PCs. Estimates are not physical measurements or synthesized timing.

## Lean trade-off

Ten simplifications per guarded method were tried after inspecting costs; none met the 0.5-point training tolerance. The displayed lean V3 was selected afterwards as an exploratory trade-off: power 9.04 to 0.69 mW, storage 48.0 to 27.5 KiB, IPC uplift +5.53% to +4.03%, novelty 2.83 to 2.0, victim latency 1278 to 1957 ps. Guarded IPC on lbm and omnetpp: -0.06% and -0.02%; unguarded -1.41% and -0.49%.

## Reproducibility status

The original chart, reported summary table and workload/settings are supplied. Exact policy source, HARCOM mappings, plotting script and raw simulator logs for this experiment have not been shared. The report identifies local source paths repro/f9/fig9_table1_measured.csv, repro/f9/fig9_signature_measured.pdf, repro/hc/stage_v3/ and repro/hc/stage_v4/. Full independent reproduction needs those files. No restricted traces are included.
