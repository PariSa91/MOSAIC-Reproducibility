# Reproduction

Read PLAN.md and HOLDOUT.md together. The original plan and the
pre-confirmation offset correction are both retained. The exact simulator
revision is c411b88755a341f4795993c194b76071e4fbdc55, with single-core
512 KiB, 16-way LLC and prefetchers disabled. Identical binaries are used for
the native baselines and new replacement-library runs. Their hashes are in
the workload job ledgers.

Restore the private parent checkpoint with its prepare.sh. Set
MOSAIC_PREVIOUS_ROOT to its recovered Round 17 worktree, MOSAIC_ROUND19_ROOT
to the restored Round 19 policy directory, and MOSAIC_ROUND20_ROOT to the
restored Round 20 policy directory. Obtain the matching traces listed in
previous-workloads.csv and acquisition.json. Use
`python restore_windows.py /path/to/verified/Athena/sources` for the exact
measured holdout phases. Run `python verify_inputs.py`.

Build with `mkdir -p bin` and
`g++ -O3 -Wall -std=c++17 -fPIC -shared policy.cc -o bin/full.so`.
Compile and run the UBSan test with
`g++ -O1 -std=c++17 -fsanitize=undefined test_challenger.cc -o bin/test_challenger`
and `bin/test_challenger`. The diff is relative to Round 20. Every generated
policy is a parameterization of policy.cc and its exact environment appears
in the per-run job ledger.

Run `python run.py training`, `python search.py`, `python run.py fresh`,
`python report.py`, `python hit_rates.py`, and `python interpret.py`.
NumPy and Matplotlib are required for search and plots. Keep previous records
in a separate directory. The private archive includes original outcome logs
and the aborted workspace attempt. The public archive includes a diagnostic
attempt inventory and parsed native counters. Search invokes no LLM or
checkpoints, so no prompt trail applies to this round.

https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-20-2026-12-30
