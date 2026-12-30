# MOSAIC V1 variants in full ChampSim

December 29, 2026. Completed 300 of 300 simulator cases. 30 of 30 native control reruns match the archived instructions, cycles and all LLC event counters.

The four Figure 3 alternatives are numbered within V1. V1.0 retains the original MOSAIC V1 controller. Five verified trace prefixes were used for 400,000 warmup and 1,550,000 measured instructions per run. The single-policy comparison uses the highest full ChampSim IPC on omnetpp among six archived replay finalists per arm. Transfer is the equal-weight mean across mcf, soplex, lbm and milc. Versions 1.0–1.4 used a 275-evaluation search budget per seed. The V0/V2 and named external-style searches had 25 proposals per run. The comparison evaluates the selected policies on previously used development windows.

| Version | Figure 3 variant | Search rule |
|---|---|---|
| V1.0 | MOSAIC V1 | Predict total hit rate and reward mechanism novelty |
| V1.1 | Archive | Score by nearby archived policies' total hit rate |
| V1.2 | Split | Rank total, demand and writeback hits separately, with novelty |
| V1.3 | Archive + lease | Archive ranking with tunable protection on insertion |
| V1.4 | Split + lease | Split ranking with tunable protection on insertion |

## 2 MiB LLC

| Search | Policy ID | omnetpp IPC | omnetpp total hit rate | Transfer IPC | Vs. LRU | Transfer total hit rate | Transfer demand hit rate |
|---|---|---:|---:|---:|---:|---:|---:|
| V1.0 MOSAIC V1 (original) | `021030100` | 0.22552 | 37.87% | 0.46261 | +0.06% | 35.00% | 7.52% |
| V1.1 Archive | `021030100` | 0.22552 | 37.87% | 0.46261 | +0.06% | 35.00% | 7.52% |
| V1.2 Split | `021030100` | 0.22552 | 37.87% | 0.46261 | +0.06% | 35.00% | 7.52% |
| V1.3 Archive + lease | `221001032_10` | 0.22551 | 37.99% | 0.46221 | -0.04% | 34.98% | 7.48% |
| V1.4 Split + lease | `221002401_10` | 0.22576 | 37.98% | 0.45794 | -0.69% | 34.90% | 7.37% |
| Random search | `021022031` | 0.22541 | 37.89% | 0.46040 | -0.34% | 35.00% | 7.52% |
| Local search | `032031230` | 0.22559 | 37.81% | 0.46171 | -0.13% | 34.99% | 7.50% |
| LRU | `a0640c22e2bba1df` | 0.22562 | 37.77% | 0.46204 | +0.00% | 34.96% | 7.46% |
| Common starting policy | `100000` | 0.22600 | 32.85% | 0.47023 | +1.37% | 28.78% | 7.48% |
| MOSAIC V2 | `acda0699e4fc1550` | 0.22911 | 36.66% | 0.48150 | +3.53% | 34.94% | 7.53% |
| Graph-of-Thought | `41e241ad58e8971b` | 0.22917 | 29.57% | 0.48607 | +4.21% | 28.77% | 7.53% |
| AlphaEvolve-style Replay | `a6e4dbcb7e080650` | 0.22922 | 30.34% | 0.48977 | +4.76% | 26.88% | 7.52% |
| FunSearch-style Top-k | `5af3879976364869` | 0.22926 | 30.51% | 0.48824 | +4.54% | 29.11% | 7.53% |
| MOSAIC V0 objective | `5ced5e75c1e23f7c` | 0.22910 | 36.41% | 0.48715 | +4.37% | 31.11% | 7.53% |

## 512 KiB LLC

| Search | Policy ID | omnetpp IPC | omnetpp total hit rate | Transfer IPC | Vs. LRU | Transfer total hit rate | Transfer demand hit rate |
|---|---|---:|---:|---:|---:|---:|---:|
| V1.0 MOSAIC V1 (original) | `021030100` | 0.21600 | 36.09% | 0.42084 | +1.24% | 31.58% | 3.54% |
| V1.1 Archive | `021030100` | 0.21600 | 36.09% | 0.42084 | +1.24% | 31.58% | 3.54% |
| V1.2 Split | `021030100` | 0.21600 | 36.09% | 0.42084 | +1.24% | 31.58% | 3.54% |
| V1.3 Archive + lease | `221001032_10` | 0.21614 | 36.40% | 0.41743 | +0.32% | 31.05% | 3.22% |
| V1.4 Split + lease | `031000032_08` | 0.21617 | 35.74% | 0.42052 | +1.05% | 31.86% | 3.48% |
| Random search | `021031221` | 0.21567 | 36.13% | 0.41962 | +0.93% | 32.10% | 3.48% |
| Local search | `021030100` | 0.21600 | 36.09% | 0.42084 | +1.24% | 31.58% | 3.54% |
| LRU | `LRU` | 0.21475 | 35.71% | 0.41626 | +0.00% | 31.68% | 2.79% |
| Common starting policy | `100000` | 0.21568 | 5.76% | 0.42339 | +1.89% | 7.61% | 3.62% |

## V1 winner mechanisms

| LLC sets | Version | Policy | Grammar decoding | Minimum set fills protected |
|---|---|---|---|---:|
| 2048 | V1.0 | `021030100` | age live mean PC-duel-count page-hit-count | 0 |
| 2048 | V1.1 | `021030100` | age live mean PC-duel-count page-hit-count | 0 |
| 2048 | V1.2 | `021030100` | age live mean PC-duel-count page-hit-count | 0 |
| 2048 | V1.3 | `221001032_10` | rankFreq live mean PC-hit-EMA PC-duel-trend | 10 |
| 2048 | V1.4 | `221002401_10` | rankFreq live mean PC-hit-trend pressure-hit-EMA | 10 |
| 512 | V1.0 | `021030100` | age live mean PC-duel-count page-hit-count | 0 |
| 512 | V1.1 | `021030100` | age live mean PC-duel-count page-hit-count | 0 |
| 512 | V1.2 | `021030100` | age live mean PC-duel-count page-hit-count | 0 |
| 512 | V1.3 | `221001032_10` | rankFreq live mean PC-hit-EMA PC-duel-trend | 10 |
| 512 | V1.4 | `031000032_08` | age drift mean PC-hit-count PC-duel-trend | 8 |

## All six finalists per variant

| LLC sets | Variant | Transfer IPC gain over LRU | Transfer total hit rate | Transfer demand hit rate |
|---:|---|---:|---:|---:|
| 2048 | Random | -0.29% | 34.99% | 7.50% |
| 2048 | Local | -0.18% | 34.99% | 7.50% |
| 2048 | V1.1 | +0.04% | 35.00% | 7.52% |
| 2048 | V1.0 | -0.08% | 35.00% | 7.52% |
| 2048 | V1.2 | +0.04% | 35.00% | 7.52% |
| 2048 | V1.3 | -0.09% | 34.92% | 7.40% |
| 2048 | V1.4 | -0.44% | 34.96% | 7.46% |
| 512 | Random | +0.75% | 31.92% | 3.34% |
| 512 | Local | +1.15% | 31.43% | 3.60% |
| 512 | V1.1 | +1.23% | 31.64% | 3.50% |
| 512 | V1.0 | +1.25% | 31.54% | 3.60% |
| 512 | V1.2 | +1.23% | 31.64% | 3.50% |
| 512 | V1.3 | +0.51% | 30.36% | 3.12% |
| 512 | V1.4 | +0.49% | 31.57% | 3.24% |

V1.0, Archive and Split selected the same implementation, `021030100`, at both cache sizes. Their distinct search rules therefore produce identical representative measurements. Both lease variants finished behind that shared unleased policy on transfer IPC at both sizes. The common starting policy had higher mean transfer IPC than every V1 representative at both sizes.

At 2 MiB, the archived native LRU is the common IPC reference. V1 preserves its original writeback-hit update semantics. The separate V1 LRU is recorded alongside the native LRU so reference sensitivity is visible on every trace.

See REPRODUCE.md for rebuild steps and results.csv for the underlying table.
