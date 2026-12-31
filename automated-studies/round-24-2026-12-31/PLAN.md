# Round 24 · LLC fill service and overlap feedback · 2026-12-31

Instrument pinned ChampSim for demand LLC fills. Time each MSHR from
allocation to fill. Integrate cycles with exactly one outstanding LLC
MSHR and subtract its cumulative value at allocation to get isolated
residence time. The remainder overlaps another allocated LLC MSHR.
These are LLC residence measurements, not retirement stalls. They
include time awaiting local fill. The low-overhead prototype uses
software metadata. Require exact paired IPC and LLC counter parity
between old and rebuilt inactive policies before accepting results.

Supply two eight-label vote weights. For a timed demand miss, add one
to the default weight at 64 and 128 service cycles in the first arm.
The second adds one at 32 and 64 isolated cycles. Hits and untimed
labels have weight one. Use the same three-quarter vote threshold,
16-fill comparison window, margin, carry rule and probe schedule.
Compare equal block, miss-count weight, signed contextual credit and
fixed probe. The runner-up has all seven variants. The cold challenger
has probe, equal block, miss-count and isolated variants. Include
native incumbent and exact R23 in the rebuilt runner, and native stock
LRU, SHiP++ and Hawkeye as independent counter baselines.

Mcf, canneal and cactu_s3477 remain development. Two seeds 240011–240012,
200k warmup and 1.4M ROI. Fix the existing mean/minimum IPC-to-LRU
objective. Compare ridge novelty, performance-only ridge, nearest and
uniform with shared menus, eight proposals and three search seeds
2401–2403. Earliest maximum wins. The weighting mechanisms are supplied.
Search invokes no language model.

Try the WRF source again and attempt the later phase of Streamcluster.
Use the Raytrace source if fewer than two preferred inputs verify.
The prospective WRF screen and confirmation are [105M,106.5M) and
[113M,116M). For the familiar PARSEC sources, screen at [127M,128.5M)
and confirm at [130M,133M), after Round 23. Use no observed IPC or
screening result to include or exclude a verified workload. Use the
existing activity threshold of 1,000 full-set checks and 12 demand
labels per million exact warmup plus ROI instructions. Confirm with
every available frozen arm at 240021–240023, 400k warmup, 2.4M ROI.
Keep every case. Report instructions and cycles, aggregate and
per-workload IPC, isolation, trace provenance, hardware-state estimate
and per-proposal mechanism cosine versus published descriptors. Do
not fit or reconstruct v1 Figure 2 values.
