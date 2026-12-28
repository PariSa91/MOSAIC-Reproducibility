# Reproduce Round 11

The private archive contains the byte-identical Round 10 predecessor. Extract the archive and run bash prepare.sh at its root. This restores the nested history and verifies the SHA-256 manifest. The public folder contains the authored patch, runner, simulator configuration, raw logs and results. ChampSim and reference builds are independently obtainable from pinned sources documented in the predecessor. The public folder excludes benchmark binaries and executables.

Run python modify.py and python adapt.py in round11. Compile with g++ -O3 -std=c++17 -fPIC -shared policy.cc -o bin/full.so. To check the expiration invariant, compile test_expiry.cc with -O1 -fsanitize=undefined -std=c++17 and run the binary. Restore the archived training and diagnostic trace windows. Use fetch.py to recreate the three new slices with the exact source checksums and recorded window bounds. In a clean output directory run python run.py training, python search.py, python run.py test, python analyze.py, and python summarize.py.

Every job's expected trace, simulator, seed, command and log hash are recorded. SHA256SUMS verifies distributed files. logs.tar.gz preserves raw per-job logs and original hashes are recorded before any path sanitization. IPC uses ROI instructions/cycles. Teardown policy counters include warmup.

To reproduce the exploratory seed diagnostic, run python seed_diagnostic.py after the main test, then python analyze_seeds.py. The follow-up plan and the primary-vs-follow-up seed cohorts are retained separately.
