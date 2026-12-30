# Off-chip load prediction in gem5

This experiment observes the single-core x86 O3 load path and classic DDR timing
controller on controlled `graph` and `stream` workloads. It asks whether a
predictor could identify loads that launch a DRAM read, and when that read
becomes visible to the controller relative to the accepted O3 request.
The experiment does not issue speculative traffic or change IPC.

## Pinned observer

- Upstream gem5 v24.1.0.3 source tarball SHA-256
  `b6c1e104ec1edc5ac15f6705109c587c34e133fe633343922d62cd1a1656466b`.
- `patch_gem5.py <source>` adds the `MosaicOffchip` debug flag. It logs each
  accepted normal read from the O3 LSQ, completed read response, and actual
  DRAM burst queue insertion and removal. Bypasses through the memory
  controller write queue do not count as DDR bursts. Unsuitable operations,
  including uncacheable accesses, are excluded from O3 load observations.
- The original caches share the request object on classic-cache misses.
  Requestor, context, dynamic instruction sequence, request creation tick,
  and physical cache line jointly identify the originating request. A
  different request's overlapping same-line burst may be an MSHR merge or
  unrelated traffic. Those loads are reported as ambiguous and left out of
  the predictor-denominator. The 12,500-tick post-drain allowance is fixed.
- Completion means the response was observed at the LSQ. This does not
  classify subsequently squashed instructions as committed loads. The
  patch separately records requests already discarded or squashed when
  the response arrives. Pending requests at the edge of the log are censored.
- The predictors use 512 3-bit saturating counters per table, initialized
  to 1, incremented by 1 for exact DDR origins and decremented by 2 for
  negatives. A score of at least 6 predicts a DDR origin. The three
  fixed alternatives index by PC, by PC and offset within the physical
  page, or require agreement. Two tables occupy 384 bytes of counter
  state. Fixed-table inference is evaluated offline using the score
  available at issue and updating only when the response is observed.
  Storage and timing for a hardware implementation are outside this study.

```sh
python3 patch_gem5.py /absolute/gem5
# Build gem5.opt for X86 with a classic memory system and tracing compiled in.
scons build/X86/gem5.opt
python3 run_gem5.py --gem5 /absolute/gem5/build/X86/gem5.opt \
  --config /absolute/gem5-gardens/src/garden_se.py \
  --program /absolute/gem5-gardens/bin/garden-workload --output observer-runs
python3 test_observer.py
```

## Frozen runs

Each workload uses seeds 17017 and 31013 with and without the same stock L2
stride prefetcher. LRU and all other settings are fixed. Every run observes
15,000 guest loop iterations inside the marked region after the workload's
own initialization and warmup. Each setting is run with diagnostics disabled
and enabled. Committed architectural instructions, simulated cycles, ROI
bounds, and the guest checksum must match between the paired runs. Full
gem5 IPC is reported only for those simulations, where available. It is a
disabled/enabled observer parity measurement.

The earlier ChampSim experiment implements a different, active Hermes-style
mechanism. Its measured IPC effects must not be attributed to this gem5
observer or to a port of POPET.

## Stock-binary fallback

`run_gem5.py --mode stock` runs the same paired design with standard
`LSQUnit,MemCtrl` debug output. Its telemetry counts accepted O3 read requests
and MemCtrl DDR queue insertions that have exactly one preceding read
on the same 64-byte line in a fixed 25,000- or 50,000-tick window. The
analysis reports unmatched and multiple-candidate insertions. These coarse
associations can include instruction, prefetch and other traffic. They
do not identify a DDR-originating demand load, evaluate a predictor, or
measure a speculative benefit.

The small `probe_workload.c` is a separate smoke target. It maps a 16 MiB
anonymous region without clearing it through the simulated cache. The
`graph` option is a dependent scatter access sequence and `stream` walks
successive cache lines. Both conditionally store to the region. The probe
checks whether observable DDR traffic reaches the parser. Its counters
should not be combined with the shared garden workload, SPEC benchmarks,
or the active ChampSim effect.

For the official prebuilt fallback, the `ghcr.io/gem5/devcontainer:isca2024`
gem5 layer SHA-256 is
`65ea6fb6c41442bd5574d932811112e880df889f5a63cd944d24a84eb70e67a0`.
Its runtime layer SHA-256 is
`405c6a66e3a0047ca2d09d295450c857d76bcf5406723a56622c5a92d3cd235f`.
The run manifest captures the extracted gem5 executable's SHA-256.
Stock replay of any case can use the same `--mode stock` and its pinned
`--runtime` prefix when the executable uses the OCI Python libraries.

`collect_results.py` independently audits every completed stock pair
against the raw stats blocks and gem5's own IPC. It also checks that the
parsed DDR insertion total matches the memory controller read-burst count
after subtracting write-queue forwarding. `measured-stock-summary.csv`
contains the corrected ROI values. `plot_stock.py` plots the complete,
counter-verified rows of the selected run.
