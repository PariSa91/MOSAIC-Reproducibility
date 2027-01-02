# Reproduction
Extract private archive and execute top-level prepare.sh to restore prior history. Exact previous archive retained byte-for-byte. Public artifacts do not redistribute trace or binary data; acquire authorized source traces using the recorded source identifiers and hashes. For the new Facesim phase use restore_windows.py on verified original sources. For prior windows, source hashes and windows in acquisition.json; reuse exact trace windows from the restored older private archive where licensed. Full simulator revision c411b88755a341f4795993c194b76071e4fbdc55, 512 KiB 16-way LLC, one core, prefetchers disabled.
```sh
cd round29
export MOSAIC_HISTORY_ROOT=/path/to/restored/history/history-root
g++ -O3 -std=c++17 -shared -fPIC policy.cc -o bin/full.so
# exact prior timed executables restored from R28; rebuild only if necessary using build.sh
python verify_inputs.py
python run.py parity
python run.py training
python search.py
sha256sum selected.csv proposals.csv menus.json > selection.sha256
python run.py fresh
python report.py
python paired.py
```
The stage named "fresh" for compatibility includes four reused diagnostic windows plus Facesim's previously unused phase from an already seen family. Failed Radii acquisition remains explicit and is excluded from simulation plan for lack of trace. All measurements from full ChampSim, not replay. Exact raw counters/logs and command records in run-manifest.jsonl and full-logs/; use restore_logs.py. Controller histories and tag-cosine trajectories are in menus.json and proposals.csv. No external LLM endpoint called.
