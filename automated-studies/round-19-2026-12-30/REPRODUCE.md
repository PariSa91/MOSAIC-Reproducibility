# Reproduce Round 19

The study uses standalone ChampSim native runs. The single-core 512 KiB,
16-way LLC, no-prefetch configuration and the binaries are inherited from
Round 18. See config.json and the Round 18 archive or GitHub study.
The engine is pinned to c411b88755a341f4795993c194b76071e4fbdc55. The projected
job ledgers retain the executable and policy-library hashes for each run.

1. Verify SHA256SUMS in the current study. Restore the parent checkpoint and
   its nested continuation with its prepare.sh. Use MOSAIC_PREVIOUS_ROOT for
   the restored Round 17 root, and MOSAIC_ROUND18_ROOT for the directory with
   the Round 18 policy and library. Match each executable and trace to the
   manifest before running. Paths in the published ledgers use round-relative names.
2. Use policy.cc and build with
   `mkdir -p bin; g++ -O3 -Wall -std=c++17 -fPIC -shared policy.cc -o bin/full.so`.
   Compare policy.diff against the parent source. To derive the modified source
   use `python derive.py "$MOSAIC_ROUND18_ROOT/policy.cc"`. The race boundary test
   uses `g++ -O1 -std=c++17 -fsanitize=undefined test_race.cc -o bin/test_race`,
   then `bin/test_race`.
3. Stage the Round 18 development inputs identified in previous-workloads.csv at
   their parent relative paths. For confirmation, use the two verified Athena
   sources, source/checkpoint hashes and exact records in acquisition.json.
   Run `python restore_windows.py /path/to/verified/Athena/sources` to extract the exact
   confirmation windows and check both raw and compressed hashes. This round ran CF and fluidanimate. Retain the
   original acquisition manifest to match its cohort. A successful new download
   of either unavailable workload is a separate experiment.
4. From the study directory run `python run.py training`, `python search.py`,
   `python run.py fresh` and `python report.py`. Use a separate run directory
   to preserve outcomes. Install NumPy and Matplotlib for scoring and plots.
   The runner checks that the expected ROI retired and preserves failed logs.
   The analysis verifies hashes, counters and instruction/cycle arithmetic.
   Public raw excerpts are sufficient to check IPC and the new policy's event
   accounting. The private archive contains the original complete logs.
5. Source code implements a fixed grammar. Stage ledgers and histories preserve
   each proposed configuration, even when different controllers make the same
   proposal. Search evaluation looks up the native result for a queried
   policy and reveals no other performance outcomes. There are no local or
   hosted model calls in this round.

Parent Round 18 study and reproducibility chain:
https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-18-2026-12-30
