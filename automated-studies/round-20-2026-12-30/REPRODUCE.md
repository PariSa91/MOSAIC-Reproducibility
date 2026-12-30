# Reproduce Round 20

The native, single-core ChampSim engine has a 512 KiB, 16-way LLC and uses
revision c411b88755a341f4795993c194b76071e4fbdc55. Prefetchers are disabled.
See config.json and the executable hashes in the staged job records.

1. Verify the private continuation archive and restore the nested Round 19
   checkpoint via prepare.sh. Set MOSAIC_PREVIOUS_ROOT to the recovered Round 17
   root, MOSAIC_ROUND18_ROOT to the Round 18 source directory and
   MOSAIC_ROUND19_ROOT to the Round 19 source directory. The native baseline
   executables come from the same earlier ChampSim build. The public folder
   omits trace payloads and simulator binaries.
2. Review policy.diff and, optionally, rerun
   `python derive.py "$MOSAIC_ROUND19_ROOT/policy.cc"`.
   Build `mkdir -p bin` followed by
   `g++ -O3 -Wall -std=c++17 -fPIC -shared policy.cc -o bin/full.so`.
   Build the boundary test with
   `g++ -O1 -std=c++17 -fsanitize=undefined test_carry.cc -o bin/test_carry`
   and execute it.
3. Stage development traces at the relative paths in previous-workloads.csv.
   Obtain Athena inputs identified by acquisition.json, then
   `python restore_windows.py /path/to/verified/Athena/sources`. Verify source
   and slice hashes. The measured confirmation workload names come from the
   fixed acquisition manifest. Restore copies of that manifest and trace set
   before experimental alternatives.
4. In a separate work directory, execute `python run.py training`,
   `python search.py`, `python run.py fresh`, `python report.py`, and
   `python hit_rates.py`. NumPy and Matplotlib support scoring and figures.
   The runners retain failed raw outputs. Native instructions and cycles are
   the basis for IPC. All observed policy activation events include warmup.
5. See PLAN.md and the stage job plans for seeds, model choices, exact
   controls and planned coverage. The pre-performance review is in REVIEW.md. No hosted or local
   language model was called. The scripted controllers read one recorded
   native outcome for each candidate they propose. Menus and histories record
   every choice. All candidates are parameterizations of policy.cc, with exact
   environment variables and outcomes in each job ledger.

Parent study:
https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-19-2026-12-30
