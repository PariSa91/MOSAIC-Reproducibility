# Matched completed-load outcomes

The comparison uses the full protocol when both seeds finished. It uses the paired short protocol for an input when the full protocol is incomplete. The overall average gives equal weight to each workload because the measured windows differ.

- wiki-vote uses full, 131,072 recorded loads and 32,768 warm-up loads per seed.
- wine uses short recovery, 16,384 recorded loads and 4,096 warm-up loads per seed.
- gem5-release-notes uses short recovery, 16,384 recorded loads and 4,096 warm-up loads per seed.

| Input | Predictor | Correct coverage | Incorrect coverage | Risk-adjusted / 1,000 at lag 32 |
| --- | --- | ---: | ---: | ---: |
| wiki-vote | disabled | 0.000% | 0.000% | 0.00 |
| wiki-vote | address-last | 0.041% | 0.000% | 0.41 |
| wiki-vote | pc-last | 0.000% | 0.001% | -0.12 |
| wiki-vote | frozen-hybrid | 0.003% | 0.000% | 0.03 |
| wiki-vote | frozen-hybrid-address-only | 0.003% | 0.000% | 0.03 |
| wine | disabled | 0.000% | 0.000% | 0.00 |
| wine | address-last | 42.310% | 0.000% | 423.10 |
| wine | pc-last | 0.000% | 0.024% | -2.93 |
| wine | frozen-hybrid | 39.758% | 0.000% | 397.58 |
| wine | frozen-hybrid-address-only | 38.346% | 0.000% | 383.46 |
| gem5-release-notes | disabled | 0.000% | 0.000% | 0.00 |
| gem5-release-notes | address-last | 33.732% | 0.000% | 337.32 |
| gem5-release-notes | pc-last | 13.057% | 5.428% | -520.79 |
| gem5-release-notes | frozen-hybrid | 32.125% | 0.549% | 255.33 |
| gem5-release-notes | frozen-hybrid-address-only | 28.422% | 0.000% | 284.22 |
| all fixtures | disabled | 0.000% | 0.000% | 0.00 |
| all fixtures | address-last | 25.361% | 0.000% | 253.61 |
| all fixtures | pc-last | 4.352% | 1.818% | -174.61 |
| all fixtures | frozen-hybrid | 23.962% | 0.183% | 217.65 |
| all fixtures | frozen-hybrid-address-only | 22.257% | 0.000% | 222.57 |

Replay uses actual completed loads and a lag counted in selected load records. The simulator IPC recorded in the individual fixture reports belongs to the instrumented guest. The directional value predictor results characterize the replay protocol and input windows.
