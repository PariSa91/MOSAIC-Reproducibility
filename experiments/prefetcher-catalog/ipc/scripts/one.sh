#!/bin/bash
# one.sh <src> [trace-tag]  -> cs/out/<tag>/<run>__<base>.ipc (skips finished runs)
H=/home/user/workspace/repro/pf; cd $H
TAG=${2:-450.soplex-247B}; s="$1"; run=$(basename $(dirname $(dirname "$s"))); b=$(basename "$s" .cc)
mkdir -p cs/out/$TAG; o=cs/out/$TAG/${run}__$b
[ -s $o.ipc ] && exit 0
r=$(bash cs/cs_run.sh "$s" /home/user/workspace/traces/$TAG.12M.champsimtrace.gz 2000000 6000000 $o.log 2>$o.err) && echo "$r" > $o.ipc || echo FAIL > $o.fail
