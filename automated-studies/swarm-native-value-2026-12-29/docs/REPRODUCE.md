# Run the value-prediction study

The source directory contains frozen candidate lists, measured JSON logs, metrics, exact source-input hashes, and both versions of the predictor. Native trace binaries can be regenerated locally. Expect about 154 MB of uncompressed scratch for the eight streams.

1. With Python 3.12, scikit-learn, GCC and G++ available, retrieve the public files email-Eu-core.txt.gz and ca-GrQc.txt.gz from https://snap.stanford.edu/data/ into inputs/. The exact source hashes are in inputs/manifest.json. A missing graph file triggers the declared document-graph fallback and will produce different hashes. This run used both public graphs.
2. Ensure /usr/share/common-licenses contains the exact license-text input hashes and scikit-learn contains the exact bundled digits and wine files. From this directory create raw/ and runs/. Run python3 prepare.py. Verify the regenerated manifest against the delivered one.
3. Build the collector with gcc -O2 -std=c17 -Wall -Wextra -Werror collect.c -o collect. Build provenance/round1/value.cc with g++ -O3 -std=c++17 -Wall -Wextra -Werror provenance/round1/value.cc -o value. Run python3 run.py round1 round1.json. This captures the training traces on demand.
4. Build the final predictor with g++ -O3 -std=c++17 -Wall -Wextra -Werror value.cc -o value. Run python3 run.py round2 round2.json. Freeze with python3 freeze_selection.py before capturing any held-out trace. Run python3 run.py held frozen-heldout.json --held --lag 8 --lag 32 --lag 128. This command generates the evaluation inputs on its first invocation.
5. Run python3 check.py for the exact prediction fixtures, delayed causality, frozen hash and train/evaluation ordering checks. Run python3 report.py to recreate the result tables.

The little-endian on-disk record is a 24-byte tuple of static load-site identifier (uint32), direct downstream-address indicator (uint32), canonical input-object address (uint64), and observed result (uint64). Loads in the collector are explicit native volatile reads. The format is separate from ChampSim's traces.

The legacy CVP public-trace hosting and archive endpoint returned HTTP 503 from this environment. The archive catalog also specifies a login to download. The experiment took the native value-bearing path specified in the plan. See provenance/network-checks.log and the [public CVP catalog](https://perscido.univ-grenoble-alpes.fr/datasets/DS382).

Run python3 mutable.py after the frozen evaluation for the additional fixed-selection store-bearing BFS diagnostic. It keeps its results separate in mutable.csv.
