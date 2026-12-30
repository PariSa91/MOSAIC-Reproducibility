# Baseline-first gem5 results

All controllers begin from the same known stack. The three control stacks and the fixed-near candidates remain distinct references. `gem5` committed instructions and workload checksums match within each workload and seed.

The table measures the geometric mean of paired workload/seed IPC ratios. The fixed substitution is selected on development. The third comparison directly isolates learned control from the prefetch-distance alternative.

Strongest known stack on development: `known-frozen`. Fixed-control selection: `fixed-near-first`.

| Design | IPC vs frozen stack (%) | IPC vs best known (%) | IPC vs fixed (%) | DRAM reads vs frozen (%) | Pairs |
|---|---:|---:|---:|---:|---:|
| fixed-near-farthest | +0.389 | +0.389 | -0.077 | 0.003 | 8 |
| fixed-near-first | +0.466 | +0.466 | +0.000 | 0.001 | 8 |
| known-frozen | +0.000 | +0.000 | -0.464 | 0.000 | 8 |
| known-prior-joint | -0.598 | -0.598 | -1.058 | -0.149 | 8 |
| known-prior-uncoupled | -0.106 | -0.106 | -0.569 | -0.013 | 8 |
| paired-02 | +0.446 | +0.446 | -0.020 | 0.002 | 8 |
| paired-03 | +0.446 | +0.446 | -0.020 | 0.002 | 8 |
| paired-04 | +0.433 | +0.433 | -0.033 | 0.002 | 8 |
| paired-06 | +0.446 | +0.446 | -0.020 | 0.002 | 8 |
| paired-09 | +0.446 | +0.446 | -0.020 | 0.002 | 8 |
| paired-10 | +0.446 | +0.446 | -0.020 | 0.002 | 8 |
| pass-all | +0.000 | +0.000 | -0.464 | 0.000 | 8 |
| queue-only | +0.000 | +0.000 | -0.464 | 0.000 | 8 |
