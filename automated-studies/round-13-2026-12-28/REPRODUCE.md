# Reproduce Round 13

Extract the private archive and run bash prepare.sh to verify the SHA-256 inventory and restore the byte-identical Round 12 archive and its ancestry. The public folder contains the authored implementation, task configuration, runner, and trace identities and hashes. Simulator and baseline build provenance are recorded in the predecessor and reference-sources.json. The public folder excludes traces and executables.

From round13, run python modify.py and python adapt.py. Compile with g++ -O3 -std=c++17 -fPIC -shared policy.cc -o bin/full.so. Validate decision boundaries with test_admission.cc built with UBSan. Run python fetch.py to obtain the three prespecified trace slices using their recorded source hashes and offsets. Restore the inherited training and development windows as described in the predecessor.

Run python run.py training, python search.py, python evaluate.py test, python evaluate.py diagnostic, python analyze.py, and python analyze_diagnostic.py. Initial ready-window evaluations may be replayed with python evaluate.py initial. Use a clean output directory for independent reproduction. Exact instructions/cycles and hit counters are recorded, with SHA-256 verification. Raw per-job logs are inside logs.tar.gz. Teardown admission counters include warmup and describe decisions at the pre-duel leader stage.
