# Shared gem5 graph diagnostic

One seed of the shared graph benchmark used 150,000 iterations with the L2 stride prefetcher. The ROI retired 2,564,102 instructions in 15,490,407 cycles (IPC 0.1655). Predictor replay consumed the committed architectural load values from this exact ROI. The simulation ran with an unmodified O3 value path.

The trace retained 450,007 scalar loads. The first 32,768 provided predictor warm-up. The primary lag was 32 selected loads.

| Method | Correct | Wrong | Correct coverage | Risk-adjusted / 1,000 |
| --- | ---: | ---: | ---: | ---: |
| disabled | 0 | 0 | 0.00% | 0.00 |
| address-last | 0 | 0 | 0.00% | 0.00 |
| pc-last | 0 | 0 | 0.00% | 0.00 |
| frozen-hybrid | 0 | 0 | 0.00% | 0.00 |
| frozen-hybrid-address-only | 0 | 0 | 0.00% | 0.00 |
