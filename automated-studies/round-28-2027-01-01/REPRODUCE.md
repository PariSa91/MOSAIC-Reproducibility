# Reproduction
Use a fresh directory; prior archive is held byte-for-byte under history. Run top-level prepare.sh, which checks SHA-256 and restores the previous archive to history, including its historical files. All original trace sources/trace windows have hashes in previous-workloads.csv and acquisition.json. Input windows are preserved in the private archive; public users must obtain the authorized original trace files (not distributed in the public repository). Extract the recorded 64-byte instruction interval and xz-compress, checking raw SHA-256; use the prior round's restore_windows.py for byte-identical compression. No full trace is publicly rehosted here.
```sh
cd round28
export MOSAIC_HISTORY_ROOT=/path/to/restored/history/history-root
g++ -O3 -std=c++17 -shared -fPIC policy.cc -o bin/full.so
# Timed executable is the exact prior build; copy from restored Round 27.
# Or rebuild from the pinned ChampSim revision with build.sh; compare hashes and document differences.
python verify_inputs.py
python run.py parity
python run.py training
python search.py
sha256sum selected.csv proposals.csv menus.json > selection.sha256
python run.py fresh
python report.py
python factorial.py
```
The stage called 'fresh' for compatibility with older scripts represents REUSED development diagnostic windows. No independent holdout is claimed. Measured 512 KiB, 16-way, one core, no prefetcher, same warmup/ROI and baseline configuration for each matched comparison. All raw stdout/stderr losslessly encoded in full-logs; restore_logs.py decodes and verifies. See run-manifest.jsonl and auxiliary-manifest.jsonl for all invocation rows. No model endpoint was called. Local numerical search histories (menus, predicted scores, selected candidates) preserved in the corresponding files.
