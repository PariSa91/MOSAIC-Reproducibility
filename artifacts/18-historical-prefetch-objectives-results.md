# Figure 18: Historical prefetcher objective specialisation

![Figure 18 as shown in the manuscript](18-manuscript-figure.png)

Figure 18: Objective-conditioned specialisation in the prefetcher loop. From left to right, the objectives are to minimise average miss latency, minimise MPKI and maximise useful prefetches per 1,000 instructions. The upper-right panel reports useful prefetches despite the latency label on its vertical axis. The bottom row shows the corresponding IPC. Points mark reported evaluations, solid lines connect selected observations and dashed lines mark the BertiGO baselines.*

## Versions
V0

## Workloads
Historical prefetch objective runs; exact workload list for each panel not recovered.

## Configuration, measurement and selection
Common BertiGO seed, three reward metrics (miss latency, MPKI, useful-prefetch density); historical archived plot.

## Reproduction

Original plots restored; pointwise simulator logs not recovered.

[Repository reproduction instructions](../README.md).

## Evidence scope

Original archived plots; per-iteration source measurements not recovered in the available artifacts.

