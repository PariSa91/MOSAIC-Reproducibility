#!/bin/bash
set -eu
cd "$(dirname "$0")"
D=$PWD
SRC="$D/build/ChampSim-c411b88755a341f4795993c194b76071e4fbdc55"
mkdir -p repair-bin repair-obj
cp "$SRC/src/main.cc" repair-obj/main.original.cc
python - <<'PY'
from pathlib import Path
p=Path('repair-obj/main.original.cc')
s=p.read_text();old='(total_congested_cycle / uncore.DRAM.dbus_congested[NUM_TYPES][NUM_TYPES])';assert s.count(old)==1
Path('repair-obj/main.cc').write_text(s.replace(old,'(uncore.DRAM.dbus_congested[NUM_TYPES][NUM_TYPES] ? total_congested_cycle / uncore.DRAM.dbus_congested[NUM_TYPES][NUM_TYPES] : 0)'))
PY
diff -u repair-obj/main.original.cc repair-obj/main.cc > repair-main.patch || test $? -eq 1
cd "$SRC"
flags=(-O3 -std=c++17 -Iinc -include cstdint -include cstring -include limits)
g++ "${flags[@]}" -c "$D/repair-obj/main.cc" -o "$D/repair-obj/main.o"
g++ "${flags[@]}" -c replacement/llc_replacement.cc -o "$D/repair-obj/LRU.o"
g++ "${flags[@]}" -c "$D/../round05/shim.cc" -o "$D/repair-obj/R5.o"
objs=();for f in obj/src/*.o obj/branch/*.o obj/prefetcher/*.o obj/replacement/*.o; do [[ "$f" = obj/src/main.o || "$f" = obj/replacement/llc_replacement.o ]] || objs+=("$f"); done
for pair in 'LRU LRU' 'R5 R5';do read -r bin repl <<< "$pair";g++ "${objs[@]}" "$D/repair-obj/main.o" "$D/repair-obj/$repl.o" -ldl -o "$D/repair-bin/$bin";done
g++ "${objs[@]}" "$D/repair-obj/main.o" obj/replacement/llc_replacement.o -ldl -o "$D/repair-bin/sim512"
P="$D/repair-references"
python - "$P" <<'PY'
import sys,json,hashlib
from pathlib import Path
p=Path(sys.argv[1])
for n,r in json.loads((p/'sources.json').read_text()).items():
 f=p/n;assert hashlib.sha256(f.read_bytes()).hexdigest()==r['sha256']
 if n.endswith('.cc'):
  x=f.read_text();assert x.count('CACHE::llc_')==4
  (p/(n[:-3]+'_mod.cc')).write_text(x.replace('CACHE::llc_','module_'))
PY
for p in shippp hawkeye;do
 opt=NATIVE_REFERENCE;[[ "$p" = shippp ]] && opt=SHIP
 g++ "${flags[@]}" -I"$P" -D"$opt" -c "$P/adapter.cc" -o "$D/repair-obj/$p.o"
 g++ "${objs[@]}" "$D/repair-obj/main.o" "$D/repair-obj/$p.o" -ldl -o "$D/repair-bin/$p"
done
