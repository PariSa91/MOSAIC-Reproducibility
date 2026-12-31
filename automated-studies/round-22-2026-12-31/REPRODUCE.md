# Reproduction

Start with the verified Round 21 archive and run its prepare.sh. It contains
the byte-identical continuation kit recorded in parent.sha256. Set
MOSAIC_R21_CHECKPOINT to the extracted parent21 directory if it is outside
the default path. The native LRU, SHiP++ and Hawkeye executables are separate
programs from the same ChampSim build. All MOSAIC variants share the
dynamically linked sim512 runner. Executable and library digests are
recorded in the job ledgers. The simulator revision is
c411b88755a341f4795993c194b76071e4fbdc55, with one core, a 512 KiB 16-way LLC
and prefetching disabled.

Use the digest-identified traces in previous-workloads.csv and the verified
Athena sources in acquisition.json. Place the full sources in inputs and use
`python restore_windows.py /path/to/verified/Athena/sources`. If rerunning the
full input verification, place a matching copy of each source in inputs.
Run `python verify_inputs.py`. The private checkpoint also preserves the exact
prepared slices without their full source payloads.

Build the shared replacement library with
`g++ -O3 -Wall -std=c++17 -fPIC -shared policy.cc -o bin/full.so`.
Build and run the mechanism test using
`g++ -O1 -std=c++17 -fsanitize=undefined test_block.cc -o bin/test_block`
and `bin/test_block`. The source diff is relative to Round 21. Every candidate
uses exact parameter values in the native job ledgers.

Run `python run.py training`, then `python search.py`.
Run `python run.py screen`, `python screen.py`, and `python run.py fresh`.
Produce the tables and plots with `python report.py`, `python hit_rates.py`
and `python interpret.py`. Use a separate work directory for another trial.
NumPy and Matplotlib support analysis. The search uses no language model
invocations, so no model weights, prompt logs or inference responses apply.

The archived search-repair diff fixes an undefined variable before
nomination. It preserves the original scoring rule and all native outcomes.

https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-21-2026-12-30
