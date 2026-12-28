#!/bin/bash
# refs.sh <tag>: ChampSim IPC of the three kit references on one trace
cd /home/user/workspace/repro/pf; TAG=$1; mkdir -p cs/out/$TAG
for k in none ip_stride next_line; do o=cs/out/$TAG/ref__$k; [ -s $o.ipc ] || bash cs/cs_run.sh refs/$k.cc /home/user/workspace/traces/$TAG.12M.champsimtrace.gz 2000000 6000000 $o.log > $o.ipc 2>$o.err; done
