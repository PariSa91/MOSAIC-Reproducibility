# Round 23 · Demand-miss-weighted feedback · 2026-12-31

The original ChampSim replacement callback provides access type and a hit
flag, without individual demand-miss latency. This round uses demand misses
as a measurable cost proxy. The supplied eight-label block still admits a
challenger when at least three quarters of vote weight supports it. Give an
observed demand miss weight three and demand hit weight one. An expired or
censored ticket has no outcome. Compare to the original equal-weight block,
signed contextual credit, victim-only credit, fixed probing and passive
observation. Use the same runner-up and cold alternative and inherited
1/16 probing, 16-fill ticket, writeback retention and 3072 score margin.
Compare observed misses, hits, block permissions and IPC. The proxy does
not measure critical-path stall cost or the counterfactual result.

Use inherited mcf, canneal and cactu_s3477 development traces. Two execution
seeds 230011 and 230012, 200k warmup, 1.4M measured. The objective remains
half mean plus half minimum IPC divided by LRU. Ridge novelty (0.10 bonus),
performance-only ridge, nearest, and uniform use shared menus, three seeds
2301–2303 and eight evaluations each. Select the earliest maximum. Compare
all candidates to native LRU, SHiP++ and Hawkeye and inherited R21/R22.
R22 nominated the unchanged incumbent, which is equivalent to R20. The
new vote rule is supplied. No language model is called.

Try SPEC WRF 481.wrf-1254B and libquantum 462.libquantum-1343B from Athena.
Keep Streamcluster drop250M as a prespecified familiar-family check.
Use Raytrace drop23500M if fewer than two of those three sources verify.
The passive one-seed screen uses records [105M,106.5M) for the new SPEC
sources and [117M,118.5M) for the PARSEC sources. Confirmation uses
[113M,116M) for SPEC and [121M,124M) for PARSEC. Verify no overlap with
documented prior phases. Screen at 230031, warmup 200k, ROI 1M. Preserve
all verified workloads regardless of screen class. Confirm with all
settings at seeds 230021–230023, 400k warmup and 2.4M measured. Examine
per-workload and paired geometric means from instructions/cycles and keep
every replay-free run. The trajectory plot uses descriptor cosine and
does not fit the numerical endpoints of v1 Figure 2.
