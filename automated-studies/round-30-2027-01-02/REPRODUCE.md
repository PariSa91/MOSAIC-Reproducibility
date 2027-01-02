# Reproduction
Extract the private continuation archive and run top-level prepare.sh. Keep exact previous archive unchanged; its own nested preparation restores all preceding studies. Set MOSAIC_HISTORY_ROOT to the restored history/history-root. At 512 KiB, 16 ways, 64 B lines, 512 sets, single core, no prefetchers; ChampSim c411b88755a341f4795993c194b76071e4fbdc55. Both timed simulator binaries are copied byte-identically from Round 29, which includes the pinned simulator source and build script; exact compiled policy is rebuilt with command below. Acquire permitted traces using the original source identifiers and verify hashes; the public package does not include trace binaries or executable files. Use acquire30.py on an appropriately restored private tree (downloads the official source, slices trace records, verifies hashes; it does not redistribute trace files). If rerunning with available verified inputs, run verify_inputs.py without reacquisition.
```sh
cd round30
export MOSAIC_HISTORY_ROOT=/path/to/restored/history/history-root
g++ -O3 -std=c++17 -shared -fPIC policy.cc -o bin/full.so
python verify_inputs.py
python run.py parity
python run.py training
python search.py
sha256sum selected.csv proposals.csv menus.json > selection.sha256
python run.py fresh
python report.py
python paired.py
```
Each simulator invocation has a stable run ID, timestamp and raw log; the public records preserve exact combined stdout/stderr and command fields. restore_logs.py reconstructs original raw logs with hash verification. All policies are provided as source and catalogue environment parameters; previous comparators refer to their archived implementations. The 'fresh' stage name is retained for script compatibility: four reused diagnostic phases and two additional windows in previously seen workload families, not independent workload confirmation. No external model endpoint was called by the search; menus, proposals and frozen scoring record the actual numerical controller state.
