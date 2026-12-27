import run
from pathlib import Path
import csv
run.groups['CPU17']=(['xalancbmk_s','cam4_s','mcf_s'],run.D/'fresh17',200000,2200000)
pids=list(dict.fromkeys(r['id'] for r in csv.DictReader(open(run.D/'selected.csv'))))
jobs=list(dict.fromkeys(('CPU17',p,a) for p in pids+run.refs+run.catalog for a in run.groups['CPU17'][0]))
run.run(jobs,'confirmation')
