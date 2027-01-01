# Run Round 25

Use the pinned ChampSim revision in config.json and verify the original source tar with source.sha256. Its build uses one core and a 512 KiB, 16-way LLC. Bimodal branch prediction and disabled prefetchers match the parent.

The private archive contains the exact Round 24 archive as a parent. Run its prepare.sh, then construct MOSAIC_HISTORY_ROOT as a directory with round24, round23, and parent21 entries pointing to the corresponding parent folders. The private archive prepare.sh makes this layout. Baseline binaries and training traces come from the restored lineage. The training and confirmation source identities and slice hashes are in previous-workloads.csv and acquisition.json. Reproduce confirmation slices using verified source files and restore_windows.py. Do not redistribute traces with the public record.

From this study's folder, after obtaining pristine pinned source:
```sh
sha256sum -c source.sha256
bash build.sh /path/to/pristine/ChampSim
g++ -O3 -Wall -std=c++17 -fPIC -shared policy.cc -o bin/full.so
g++ -O1 -std=c++17 -fsanitize=undefined test_head.cc -o bin/test_head
./bin/test_head
python run.py parity
python verify.py parity
python verify.py inputs
python run.py training
python search.py
python run.py fresh
python report.py
python hit_rates.py
python coverage.py
```

Use a fresh output copy of the study. NumPy and Matplotlib are needed. The original nomination freeze records the exact training outcomes and trace plans before any confirmation job. Use config.json, PLAN.md, and the job ledgers for runtime and search seeds. ROI IPC uses measured instructions divided by cycles. Timing and learning event counters include warmup and can include outstanding fills at the end. Per-cycle head observation counts each matching line at most once, and counts only when the oldest instruction cannot be retired at the first retirement opportunity. It does not charge a cycle for a completed head instruction or count post-response queue delay.

The [Round 24 study](https://github.com/PariSa91/MOSAIC-Reproducibility/tree/main/automated-studies/round-24-2026-12-31) documents the parent policy and simulator build. The public manifest covers the published bytes. Original freeze and record hashes refer to the paths and byte streams used in measurement.
