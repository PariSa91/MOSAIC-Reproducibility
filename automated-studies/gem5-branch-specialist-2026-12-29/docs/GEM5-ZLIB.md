# Native gem5 zlib branch diagnostic

This diagnostic uses the first 4,096 bytes of RFC 1951 and upstream zlib `deflate.c`. The guest warms up with one level-6 compression and measures a second compression in the ROI. It verifies the round trip and checksum after the ROI. Both inputs and all settings were fixed before the short-input runs. The program is a real statically linked compression implementation. The two small inputs limit scope to this test.

| Input | Direction | Committed instructions | Cycles | IPC | IPC vs. stock | Committed direct conditional misses |
|---|---|---:|---:|---:|---:|---:|
| rfc1951.txt | stock | 512,556 | 545,658 | 0.939336 | +0.000% | 6,930 |
| rfc1951.txt | tage-8k | 512,556 | 549,162 | 0.933342 | -0.638% | 7,120 |
| rfc1951.txt | mpp-tage-8k | 512,556 | 549,419 | 0.932905 | -0.685% | 6,978 |
| deflate.c | stock | 519,544 | 565,126 | 0.919342 | +0.000% | 7,729 |
| deflate.c | tage-8k | 519,544 | 563,497 | 0.922000 | +0.289% | 7,567 |
| deflate.c | mpp-tage-8k | 519,544 | 563,730 | 0.921619 | +0.248% | 7,447 |

The exact full-width RFC stock and TAGE tests timed out under host contention. Subsequent full-width cases were recorded as deferred. The shorter runs leave those full-width performance measurements missing.

Reproduce from `gem5_compress_workload.c`, `gem5-compress-inputs.csv`, `gem5-compress-prefix-frozen.json`, and the manifest and logs in `gem5-runs/branch-zlib-prefix-v24-0`.
