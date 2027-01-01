# Reproduction
The private continuation contains the complete preceding archive byte-for-byte. Extract and run its prepare.sh in a new directory, then set MOSAIC_HISTORY_ROOT to a directory containing symlinks parent21 and round25 (the parent archive's history-root/parent21 and round25). Preserve the parent archive and previous results. Use exact pinned ChampSim source revision and configuration in config.json; use build.sh with pristine source if the archived executables are unavailable. Source hashes and executable hashes identify the actual measured binaries, rather than asserting byte-identical builds across toolchains. The replacement library is dynamically loaded by shim.cc.
```sh
g++ -O3 -std=c++17 -shared -fPIC policy.cc -o bin/full.so
# If rebuilding executables: bash build.sh /path/to/pinned/ChampSim
export MOSAIC_HISTORY_ROOT=/path/to/history-root
# Training traces: previous-workloads.csv identifies exact hashes and parent paths.
# Fresh slices: obtain authorized originals from acquisition.json; put them in a source directory.
python restore_windows.py /path/to/original-traces
python run.py parity
python run.py training
python search.py
python run.py fresh
python report.py
python stage.py
```
The original slice.py records acquisition in the run environment; restore_windows.py is the portable hash-checking reproduction. Runtime settings and all executable/library/trace hashes are preserved in individual job records. stdout and stderr were intentionally combined by the harness, without truncation, and raw files are losslessly encoded in public records. IPC is ROI instructions/cycles. Learning/timing counters include warmup. The two-slot physical software array is reserved even in one-slot configurations; logical active capacity is 12 KiB or 24 KiB, plus 8 bytes credit and 32 bytes block state. No measured area/power or RTL timing. No LLM endpoint, prompt transcript, or model memory was involved in candidate generation or selection; the present assistant authored the frozen code and plan. Controller state (menus, score table, chosen histories) is saved. No unrestricted trace or simulator binary is published.
