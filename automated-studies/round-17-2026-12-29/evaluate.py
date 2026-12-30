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
    cli.add_argument('cohort',choices=['development','fresh'])
    cohort=cli.parse_args().cohort
    run([job for job in plan() if job[0]==cohort],cohort)
