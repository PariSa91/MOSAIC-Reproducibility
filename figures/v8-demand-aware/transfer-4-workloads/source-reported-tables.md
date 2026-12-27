# Measurement report, version 12 (December 27, 2026): relevant data extracts
The reported experiment uses the V5 label for the paper's V8. Extracts below are retained verbatim.

Status at 8:40 AM EST, December 27, 2026. Everything below is measured; nothing is extrapolated. Runs still in progress are listed as unfinished.

- Four workloads, IPC change against LRU, 46 of 46 runs complete. V5 columns are raw / LRU fallback / SHiP++ fallback; lean V5 is raw / LRU fallback.

| Policy | soplex (search) | omnetpp | lbm | mcf | Geomean of four (fallback as stated) |
|---|---|---|---|---|---|
| V5 chain 7 (leader) | +9.36 / +9.24 / +11.04 | -3.71 / -0.34 / +0.16 | +4.46 / +4.23 / +9.01 | +0.13 / +0.02 / +25.24 | LRU fallback +3.22, SHiP++ fallback +11.00 |
| V5 chain 6 | +9.23 / +8.46 / +10.81 | +0.37 / +0.51 / +0.31 | 0.00 / 0.00 / +8.42 | 0.00 / 0.00 / +25.23 | +2.18, +10.84 |
| V5 chain 8 | -1.01 / -0.97 / +10.72 | -2.61 / -0.08 / +0.19 | +0.56 / +0.50 / +8.90 | +7.53 / +7.30 / +25.60 | +1.63, +10.99 |
| V5 lean (trade-off) | +7.67 / +7.60 | -4.01 / -0.29 | +4.90 / +4.67 | +7.93 / +7.70 | LRU fallback +4.87 |
| AlphaEvolve-style chain 8 (leader) | +7.42 | +0.35 | -1.72 | +13.68 | +4.76 |
| AlphaEvolve-style chain 7 | +10.17 | -1.74 | +8.53 | +26.29 | +10.37 |
| GoT chain 8 (leader) | +6.29 | +0.26 | -1.83 | +5.94 | +2.60 |
| SHiP++ official | +11.16 | +0.20 | +8.49 | +28.32 | +11.59 |

- V5's own gain does not carry across workloads: the leader gains +0.02% on mcf, where SHiP++ gains +28.32% and AlphaEvolve-style chain 7 gains +26.29%. Chain 6 reproduces LRU's IPC exactly on lbm and mcf. Chain 8 loses to LRU on soplex, its own search workload (-0.97%).

- V5 searched on omnetpp only, chain 6, full simulator on omnetpp: -0.08% raw, -0.01% with LRU fallback. Confirms the null result of the omnetpp chains.

- Official sources on all ten workloads, IPC change against LRU (SHiP++ / Hawkeye): omnetpp +0.20 / +0.10; soplex +11.16 / +11.94; lbm +8.49 / +14.03; mcf +28.32 / +18.08; hmmer +2.47 / +2.29; milc +1.54 / +0.86; zeusmp -0.19 / -0.17; bzip2 -0.08 / +0.26; gobmk and namd 0; geomean +4.87 / +4.53. The official Hawkeye is the reference from here on.

- Correction (December 27, 10:00): the selected policy of AlphaEvolve-style chain 7 reaches +10.17% IPC on soplex with 25 model calls, above the V5 leader (+9.24% with LRU fallback, +9.36% raw). The leaderboard rule (per method, the chain with the highest search score) picked AlphaEvolve-style chain 8 (+7.42%), and chain 7's IPC was first measured in the ten-workload runs. V5 leads soplex IPC among the leaderboard policies only. Per method over three soplex chains: AlphaEvolve-style +4.45%, +7.42%, +10.17%; V5 with LRU fallback -0.97%, +8.46%, +9.24%.

- Hardware cost of AlphaEvolve-style chain 7 (verified port, 0 mismatches on 6,129,000 soplex accesses): 9.0 KiB (two-bit ages plus a 4,096-entry two-bit PC table, less than LRU's 16.0 KiB), 0.56 M transistors, 0.39 mW, 636 ps victim path, panel novelty 2.0. Against every MOSAIC variant in the table (LRU fallback) it has higher soplex IPC, less storage, less power, a shorter victim path and fewer model calls; MOSAIC is ahead on novelty only (2.33 to 2.83 against 2.0). Against SHiP++ it has 1.0 point less IPC at 38% of the storage and the same power (0.39 against 0.38 mW).

| AlphaEvolve-style chain 7 (not the leaderboard pick) | 0.3043 (+10.17%) | 50.4% / 41.7% | 2.0 | 25 | 40.7 points | 9.0 KiB | 0.56 M | 0.39 mW | 636 / 932 ps |
