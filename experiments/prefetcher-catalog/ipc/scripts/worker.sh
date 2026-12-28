#!/bin/bash
# worker.sh: takes the first unfinished "src tag" line of cs/jobs.txt, runs it, repeats. Lines nearer the top have priority.
cd /home/user/workspace/repro/pf; mkdir -p cs/locks
while [ ! -e cs/STOP ]; do
  got=0
  while read -r s tag; do
    [ -z "$s" ] && continue
    run=$(basename $(dirname $(dirname "$s"))); b=$(basename "$s" .cc); o=cs/out/$tag/${run}__$b
    [ -s $o.ipc ] || [ -e $o.fail ] && continue
    mkdir cs/locks/${tag}__${run}__$b 2>/dev/null || continue
    cs/one.sh "$s" "$tag"; got=1; break
  done < cs/jobs.txt
  [ $got = 0 ] && sleep 15
done
