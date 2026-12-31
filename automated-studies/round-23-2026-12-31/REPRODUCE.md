# Reproduction

The simulator is ChampSim revision c411b88755a341f4795993c194b76071e4fbdc55.
The configuration uses one core, a 512 KiB 16-way LLC and disabled
prefetchers. Job manifests pin separate native baseline executables,
the shared sim512 runner and all policy libraries.

Extract the Round 22 checkpoint and run its prepare.sh. Set
MOSAIC_R22_SOURCE to its round22 directory and MOSAIC_R21_CHECKPOINT to
the prepared parent21 directory. The new private archive includes the
verified Round 22 ZIP and its nested history. For input files use
previous-workloads.csv and acquisition.json. Verify full Athena source
digests when available, then run
`python restore_windows.py /path/to/verified/Athena/sources` to reproduce
the slices. Run `python verify_inputs.py` for trace and executable
identity checks.

Build using `mkdir -p bin` and
`g++ -O3 -Wall -std=c++17 -fPIC -shared policy.cc -o bin/full.so`.
Build and run the fixture with
`g++ -O1 -std=c++17 -fsanitize=undefined test_weight.cc -o bin/test_weight`
and `bin/test_weight`. policy.diff is relative to Round 22. The actual
parameters implementing all candidates are in the native job ledgers.

Run `python run.py training`, `python search.py`, `python run.py screen`,
`python screen.py` and `python run.py fresh`, in that order. Preserve
the scored outputs and stage hashes in a separate run directory. Compute
tables and figures with `python report.py`, `python hit_rates.py` and
`python interpret.py`. Analysis uses NumPy and Matplotlib. All IPC is
instructions divided by cycles from full native simulator logs. The
weighted signal uses demand type and hit status without latency access.

https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-22-2026-12-31
