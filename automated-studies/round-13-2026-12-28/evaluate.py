from run import *
import argparse

def plan():
    selected=list(csv.DictReader((D/'selected.csv').open()))
    planned=[]
    for r in selected:
        seed=int(r['runtime_seed'])
        for w in ('development','fresh'):
            for app in sources[w]:
                planned.extend((w,p,app,seed) for p in [r['id'],*refs])
    return list(dict.fromkeys(planned))

if __name__=='__main__':
    cli=argparse.ArgumentParser()
    cli.add_argument('stage',choices=['initial','test','diagnostic'])
    stage=cli.parse_args().stage
    jobs=plan()
    if stage=='initial':
        jobs=[j for j in jobs if j[0]=='development' or sources[j[0]][j[2]].is_file()]
    if stage=='diagnostic':
        selected=list(csv.DictReader((D/'selected.csv').open()))
        parents=sorted({s['id'].split('_')[0] for s in selected if s['arm']=='MOSAIC'})
        jobs=[('development',f'{pid}_{code}','mcf_s',seed) for pid in parents
              for code in codes for seed in (100021,110021)]
    run(jobs,stage)
