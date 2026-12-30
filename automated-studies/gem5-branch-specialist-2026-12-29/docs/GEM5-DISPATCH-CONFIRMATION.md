# Native gem5 dispatch confirmation

The branch development winners were frozen before testing two additional seeded dispatch realizations. Each x86 ELF contains its own seeded data. All eight cases ran 10,001 warmup loop iterations and 40,000 measured iterations in the same gem5 v24.0.0.0 topology. Every measurement matched its seed’s separately executed native guest checksum. The four combinations isolate the direction predictor and indirect target history; both use the same 256-set, two-way target table.

| Configuration | Seed 83 IPC | Seed 107 IPC | Geometric-mean IPC vs. stock |
|---|---:|---:|---:|
| Stock Tournament + three targets | 0.931332 | 0.883358 | +0.000% |
| Stock Tournament + six targets | 0.941089 | 0.878037 | +0.219% |
| MPP-TAGE 8 KiB + three targets | 0.928304 | 0.876472 | -0.553% |
| MPP-TAGE 8 KiB + six targets | 0.935205 | 0.867121 | -0.718% |

| Seed | Configuration | Committed direct conditional misses | Committed indirect-call misses |
|---|---|---:|---:|
| 83 | Stock Tournament + three targets | 12 | 31,964/40,000 |
| 83 | Stock Tournament + six targets | 12 | 31,270/40,000 |
| 83 | MPP-TAGE 8 KiB + three targets | 1,193 | 31,964/40,000 |
| 83 | MPP-TAGE 8 KiB + six targets | 963 | 31,270/40,000 |
| 107 | Stock Tournament + three targets | 12 | 33,515/40,000 |
| 107 | Stock Tournament + six targets | 12 | 33,946/40,000 |
| 107 | MPP-TAGE 8 KiB + three targets | 600 | 33,516/40,000 |
| 107 | MPP-TAGE 8 KiB + six targets | 576 | 34,017/40,000 |

These are new data initializations of the same dispatch workload. The two compiled seed images and all simulator logs are pinned in the protocol, per-stage manifests and verified table. The real zlib prefix experiment reports a separate direction-predictor transfer check.
