#!/bin/bash
# cs_run.sh <cand.cc> <trace.gz> <warmup> <sim> <out.log> [extra g++ flags]  -> links the candidate into ChampSim and runs it
set -e
H=/home/user/workspace/repro/pf; C=/home/user/workspace/ChampSim; T=$(mktemp -d /tmp/csr.XXXXXX)
g++ -O3 -std=c++17 -w -I $H/inc ${@:6} -c -o $T/cand.o "$1"
g++ -o $T/cs $(cat $H/cs/objs.txt) $T/cand.o -llzma -lz -lbz2 -lfmt
$T/cs --warmup-instructions $3 --simulation-instructions $4 "$2" > "$5" 2>&1
rm -rf $T
grep "^CPU 0 cumulative IPC" "$5" | tail -1 | sed "s/.*cumulative IPC: \([0-9.]*\).*/\1/"
