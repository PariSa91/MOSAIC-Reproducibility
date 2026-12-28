from run import *
jobs=[]
for r in csv.DictReader(open(D/'selected.csv')):
    s=int(r['runtime_seed'])
    for w in ['fresh','development']:
        for app,trace in sources[w].items():
            if not trace.is_file(): continue
            jobs.extend((w,policy,app,s) for policy in [r['id'],*refs])
run(list(dict.fromkeys(jobs)),'phase1')
