from run import *
from collections import Counter
import pandas as pd
import numpy as np

def main():
    seen=set()
    report=[]
    for stage in ('training','initial','test','diagnostic'):
        rows=[json.loads(line) for line in (D/(stage+'-jobs.jsonl')).read_text().splitlines()]
        plan=json.loads((D/(stage+'-job-plan.json')).read_text())
        assert len(rows)==len(plan),stage
        print(stage,Counter(r['status'] for r in rows))
        for r in rows:
            key=(r['window'],r['id'],r['app'],r['runtime_seed'])
            if r['status'] in ('complete','existing'):
                assert sha(path(key))==r['sha256']
                seen.add(key)
                d=parse(key)
                if d['id'].endswith(('_final','_qualified')):
                    assert d['counter_actualFinalChanges']<=d['counter_projectedFinalChanges']
    for p in sorted((D/'download').glob('*.json')):
        j=json.loads(p.read_text())
        if j['status']=='complete':
            assert sha(D/'fresh'/j['filename'])==j['trace_sha256']
    data=pd.read_csv(D/'paired.csv')
    parity={}
    for w,g in data.groupby('window'):
        g=g[g.status.eq('complete')]
        index=['app','seed']
        a=g[g.arm.eq('prequalified')].set_index(index)
        b=g[g.arm.eq('R13')].set_index(index)
        pairs=a.index.intersection(b.index)
        match=(a.loc[pairs,['instructions','cycles','demand_hit_rate','total_hit_rate']]==b.loc[pairs,['instructions','cycles','demand_hit_rate','total_hit_rate']]).all(axis=1)
        parity[w]=(int(match.sum()),len(pairs))
    print('Full ChampSim unique successful runs',len(seen),'parity with Round 13',parity)
    print('Fresh matched pairs by arm',data.query("window=='fresh' and status=='complete'").groupby("arm").size().to_dict())
    return len(seen),parity
if __name__=='__main__':main()
