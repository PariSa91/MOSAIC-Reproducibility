#!/bin/bash
# hcmp.sh <trace-stem> <warm> <sim>: rerun only the harness for every calibration prefetcher
cd /home/user/workspace/repro/pf; T=$1
while read n src fl; do g++ -O2 -std=c++17 -w -I inc $fl -o /tmp/hc_$n $src harness_pf.cc && /tmp/hc_$n streams/$T.pfs $2 $3 > cal/out/${T}_$n.h; done < cal/list.txt
python3 cal/sum.py | grep "^$(echo $T | cut -c1-10)"
