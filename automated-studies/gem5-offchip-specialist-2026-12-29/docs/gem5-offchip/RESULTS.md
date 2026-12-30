# December 29, 2026 off-chip gem5 status

The official v24.0 binary measured genuine timing, with the same simulated
commit count, cycles, ROI, and guest checksum for the observer-on and
observer-off run of each completed pair. The parser's DDR queue counts also
agree with the memory controller counters in the audited pairs below.

| Workload | Seed | L2 | Committed instructions | Cycles | IPC | DDR queue insertions | One prior load | Multiple prior loads | No prior load |
|---|---:|---|---:|---:|---:|---:|---:|---:|---:|
| Dependent scatter probe, 2,000 steps | 17017 | Off | 32,052 | 528,621 | 0.060633 | 2,006 | 2,000 | 0 | 6 |
| Dependent scatter probe, 15,000 steps | 17017 | Off | 240,255 | 3,942,568 | 0.060939 | 15,006 | 14,999 | 0 | 7 |
| Dependent scatter probe, 15,000 steps | 17017 | Stride | 240,255 | 3,944,243 | 0.060913 | 15,006 | 14,999 | 0 | 7 |
| Dependent scatter probe, 15,000 steps | 31013 | Off | 240,255 | 3,946,202 | 0.060883 | 15,004 | 14,999 | 0 | 5 |
| Dependent scatter probe, 15,000 steps | 31013 | Stride | 240,255 | 3,943,281 | 0.060928 | 15,004 | 14,999 | 0 | 5 |
| Sequential stream probe, 15,000 steps | 17017 | Off | 225,255 | 457,704 | 0.492141 | 15,002 | 15,000 | 0 | 2 |
| Sequential stream probe, 15,000 steps | 17017 | Stride | 225,255 | 425,540 | 0.529339 | 15,006 | 2,347 | 0 | 12,659 |
| Sequential stream probe, 15,000 steps | 31013 | Off | 225,255 | 362,223 | 0.621868 | 11,252 | 11,249 | 0 | 3 |
| Sequential stream probe, 15,000 steps | 31013 | Stride | 225,255 | 346,033 | 0.650964 | 11,249 | 1,752 | 0 | 9,497 |
| Shared graph, 800 steps | 17017 | Off | 13,713 | 167,607 | 0.081816 | 576 | 2 | 569 | 5 |
| Sequential stream probe, 2,000 steps | 17017 | Off | 30,052 | 61,714 | 0.486956 | 2,003 | 2,000 | 0 | 3 |
| Sequential stream probe, 2,000 steps | 17017 | Stride | 30,052 | 56,572 | 0.531217 | 2,010 | 317 | 0 | 1,693 |

A prior load means an accepted O3 read of the same 64-byte line within
25,000 ticks before the controller enqueues the read. The median separation
among uniquely associated events was 9,324 ticks (28 CPU cycles) in the
scatter and shared graph rows and in the unprefetched stream. It was
4,995 ticks (15 CPU cycles) in the stream with stride prefetching. The near-universal associations on the
single-load scatter probe do not generalize to the independent shared graph
workload. Most graph insertions had multiple preceding O3 loads. This
illustrates the need for request-origin instrumentation before scoring an
off-chip predictor using those events.

The stock stride prefetcher improves IPC by 9.09% on the 2,000-step stream
and changes the fraction of reads with a single preceding same-line O3 load
from 2,000/2,003 to 317/2,010. It issues 7,530 prefetches into the L2 path, of
which 280 are counted useful. On the 15,000-step dependent-scatter probe,
the matched IPC changes for the two seeds are −0.0425% and +0.0741%.
The stride prefetcher issues zero prefetches during both scatter ROIs.
These runs demonstrate that the stock-trace association counts depend on
access pattern and on the prefetch setting.

Gem5 v24.1.0.3 instrumentation and delayed-label predictor evaluation code
are included in this folder. The native run needs the patched binary, which
had not linked when these rows were collected. Gem5 stock measurements
support observation parity and line association. The measured IPC effects
of issuing early memory reads belong to the prior, separately executed
ChampSim study.

## Long-grid summary

All eight predeclared long-grid settings passed the ROI/checksum and DDR counter audits. Relative to no L2 prefetching, stock L2 stride changes geometric-mean IPC by +0.0158% on dependent scatter and +6.1088% on the sequential stream across the two seeds. The exact-attribution v24.1 patch and observer classifier are retained as source and fixture tests. No validated patched gem5 executable was produced during this round. The stock measurements establish real baseline and configuration effects under this configuration.
