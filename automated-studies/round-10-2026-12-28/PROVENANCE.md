# Source provenance

This experiment derives its typed replacement policy and runner from MOSAIC Search Round 09. The parent.cc file is the exact Round 09 source. modify.py applies the new policy change. The primary search shares candidate menus by seed and uses the predecessor's feature groups. make_runner.py and make_search.py preserve the source transformations. Each policy is the combination of a parent key and the exact configuration in the runner and recorded job plan.

The repaired ChampSim executable and native reference ports are from the verified predecessor. Pinned revision and reference URLs are recorded in config.json and reference-sources.json. The public release reproduces the authored search and policy code and excludes separately licensed upstream simulator, baseline source, and trace binaries. The private continuation retains the byte-identical predecessor ZIP and verified new slices.
