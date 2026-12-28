#!/bin/bash
# run_cal.sh <trace-stem> <warm> <sim> : ChampSim and harness for every calibration prefetcher
cd /home/user/workspace/repro/pf; T=$1; W=$2; S=$3; mkdir -p cal/out
run1() { n=$1; src=$2; shift 2; o=cal/out/${T}_${n}; [ -s $o.ipc ] && return
  g++ -O2 -std=c++17 -w -I inc "$@" -o /tmp/calh_${T}_$n $src harness_pf.cc && /tmp/calh_${T}_$n streams/$T.pfs $W $S > $o.h
  cs/cs_run.sh $src ../../traces/$T.12M.champsimtrace.gz $W $S $o.log "$@" > $o.ipc; }
export -f run1; export T W S
cat cal/list.txt | xargs -P 2 -L 1 bash -c 'run1 "$@"' _
