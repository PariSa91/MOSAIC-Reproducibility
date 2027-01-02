#!/usr/bin/env bash
set -euo pipefail
D=$(cd "$(dirname "$0")" && pwd)
cd "$1"
sed -i 's/((n | 63) + 1) \/ 64/(n + 63) \/ 64/' inc/set.h
sed -i 's/^#define LLC_SET NUM_CPUS\*2048/#define LLC_SET NUM_CPUS*512/' inc/cache.h
cmp branch/bimodal.bpred branch/branch_predictor.cc
cmp prefetcher/no.l1d_pref prefetcher/l1d_prefetcher.cc
cmp prefetcher/no.l2c_pref prefetcher/l2c_prefetcher.cc
python - <<'PY'
from pathlib import Path
p=Path("src/main.cc")
s=p.read_text()
a="(total_congested_cycle / uncore.DRAM.dbus_congested[NUM_TYPES][NUM_TYPES])"
assert s.count(a)==1
p.write_text(s.replace(a,"(uncore.DRAM.dbus_congested[NUM_TYPES][NUM_TYPES] ? "+a[1:-1]+" : 0)"))
PY
python "$D/instrument.py" "$PWD"
python "$D/instrument_head.py" "$PWD"
mkdir -p obj/{src,branch,replacement,prefetcher} bin "$D/bin"
flags=(-O3 -std=c++17 -Iinc -include cstdint -include cstring -include limits)
make -B -j8 CFlags="${flags[*]} -c"
cp bin/champsim "$D/bin/timedLRU"
g++ "${flags[@]}" -c "$D/shim.cc" -o obj/replacement/llc_replacement.o
g++ obj/src/*.o obj/branch/*.o obj/replacement/*.o obj/prefetcher/*.o -ldl -o "$D/bin/timed512"
