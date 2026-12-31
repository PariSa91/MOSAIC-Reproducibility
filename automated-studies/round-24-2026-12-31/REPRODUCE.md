# Reproduction

The simulator is ChampSim c411b88755a341f4795993c194b76071e4fbdc55.
The comparison uses one core, a 512 KiB 16-way LLC, bimodal prediction
and prefetchers disabled. The original native LRU, SHiP++ and Hawkeye
executables are pinned separately in the job ledgers. Original and
rebuilt IPC instructions/cycles and LLC counter parity are recorded for
native LRU and the inherited MOSAIC policy.

Extract the Round 23 checkpoint, run its prepare.sh and set
MOSAIC_HISTORY_ROOT to a directory with round23 and parent21 as
siblings. The new private archive's prepare.sh makes that layout.
Obtain the pinned source tarball and verify source.sha256. Work in a
fresh extraction. Build the instrumented executables with
`bash build.sh /path/to/unmodified/ChampSim-source`. Build the policy
with `g++ -O3 -Wall -std=c++17 -fPIC -shared policy.cc -o bin/full.so`.
Compile `test_timing.cc` with `-O1 -std=c++17 -fsanitize=undefined`
and run it. The policy diff is relative to Round 23.
The instrumented cache diff and adapter implement the per-fill timing ABI.

Use previous-workloads.csv and acquisition.json for precise input file
identifiers and checksums. Obtain the full Athena sources and use
`python restore_windows.py /path/to/sources` to generate the phases.
The private checkpoint includes the prepared slices. Verify them
against the acquisition record and run `python verify_inputs.py`.

Run `python run.py parity` and `python parity.py` before collecting IPC.
Then run `python run.py training`, `python search.py`,
`python run.py screen`, `python screen.py` and `python run.py fresh`.
The tables and plots come from `python report.py`, `python hit_rates.py`
and `python interpret.py`. NumPy and Matplotlib are required. Keep
an independent directory when rerunning measurements.

All timing and IPC come from native simulation. The overlap
instrument covers occupied LLC MSHRs, including times when a local
fill is blocked. Retirement-critical time is unmeasured. Warmup is
included in event counters. See PLAN.md for the frozen thresholds,
controller rules, seeds, and comparisons. No model inference was used.

https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-23-2026-12-31
