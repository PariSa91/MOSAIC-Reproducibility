# Reproduction
This round reused the exact R26 compiled ChampSim executable and baseline binaries; the new shared library was rebuilt from policy.cc. The source revision and simulator configuration are in config.json; source.sha256, binaries.sha256 and individual job records identify the measured bytes. build.sh and patches reconstruct the instrumented simulator from the pinned source. Whole prior private archive retained unchanged. Extract its complete nested history then link parent21 and round26 in MOSAIC_HISTORY_ROOT. Public source is only the experiment code and modifications; no trace data, executables or restricted/unlicensed external source. Source and trace hashes in acquisition.json and previous-workloads.csv.

    g++ -O3 -std=c++17 -shared -fPIC policy.cc -o bin/full.so
    # If simulator rebuild needed: bash build.sh /path/to/pinned/ChampSim
    export MOSAIC_HISTORY_ROOT=/path/to/history-root
    # Obtain exact source traces from their original authorized distribution, then:
    python restore_windows.py /path/to/original-traces
    python run.py parity
    python run.py training
    python search.py
    # Only after nomination is frozen:
    python run.py fresh
    python report.py

Use a fresh directory; commands append ledgers. All measurements are full ChampSim (not replay). Warmup/ROI specified in config.json and each command. IPC recomputed from ROI instructions/cycles, hit rates from ROI counters; policy event counts include warmup. For every invocation the full combined stdout/stderr is encoded losslessly in full-logs/*.jsonl; decode with restore_logs.py and compare hashes. run-manifest.jsonl indexes every run. Model calls in the experiment: zero. Controller menus, descriptors, predictions and selection history saved.
