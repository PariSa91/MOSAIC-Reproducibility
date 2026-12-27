# MOSAIC V7: delayed regret and queue-price policy study (Round 07)

December 27, 2026. This folder contains source, frozen designs, workload manifests and all 504 full ChampSim run records, with matched controls and ablations. No restricted trace binaries are included. The selected policy matched the performance-only search and trailed the inherited ungated parent; novelty-guidance or delayed-credit benefits are not established. The reference policies are archived native ports, not independently validated official implementations.

## Reproduction

1. Read [workloads and settings](workloads--SETUP.md), [frozen plan](code--PLAN.md), and [CPU2017 plan](code--ADDITIONAL-PLAN.md).
2. Extract code--source-and-build.zip to a clean directory. Extract results--measurement-records.zip and all six results--raw-*.zip into its round07/ directory; keep originals read-only. Python 3.12 with numpy 2.3.5, pandas 2.2.3, matplotlib 3.10.8. Run python verify.py, python analyze.py, python summarize.py, python key_findings.py; run python search.py to reproduce proposal selection. From round07/ only, in a copy.
3. For a fresh run, fetch ChampSim revision c411b88755a341f4795993c194b76071e4fbdc55 from https://codeload.github.com/ChampSim/ChampSim/zip/c411b88755a341f4795993c194b76071e4fbdc55 into kit/champ/c2019.zip (SHA256 1ada806fe699dec26406a57622c0893a0d4a55a01fb72a8c53f87bc26d9b98ff). Build round05 and round06 with bash build.sh, then in round06 run python fetch_reference.py and bash repair-build.sh. Build round07 (mkdir -p bin; bash build.sh). Record different compiler/binary hashes; do not change historical hashes.
4. Use source manifests and scripts to recover inputs: run round06/fetch.py, round04/fetch.py, round07/fetch.py and round07/fetch17.py in their respective directories. W2 CRC2 uses a 2.5M instruction slice starting at 18M, 64-byte records, XZ preset 1, under r02/round02/W2/traces/. Use exact trace hashes. Create output directories as necessary. Source and trace bytes are not redistributed.
5. In a fresh run copy without existing logs, run python run.py training, python search.py, python run.py test, python run17.py, and the verification and analysis above.

## Results

- [Full report](results--RESULTS.md), [CPU2017 plot](results--cpu17-comparison.pdf), [all proposals](results--proposals.csv), [per-workload results](results--by-workload.csv).
- All seven additional local windows: geometric-mean IPC uplift +2.808% over LRU, +1.511% over SHiP++, +1.143% over Hawkeye and 0% over the matched performance-only control. CPU2017 alone: +6.462% vs LRU, but the ungated inherited parent reached +6.778%. This is a useful performance observation, not proof of substantial mechanism novelty or a search advantage.
- All code (code-- prefix), workloads (workloads-- prefix) and results/logs (results-- prefix) are available here; original relative paths in the source and measurement-record archives are preserved.
