#!/usr/bin/env python3
# Applies the selection rule fixed in PROTOCOL_PREFETCH.md and writes all.json (every proposal) and sel.json (catalog entries).
import json,glob,os,re
P='/home/user/workspace/repro/pf'
QUOTA={'topk':14,'replay':14,'got':14,'v3':20,'v4':18,'v8':20}
A=[]
for f in sorted(glob.glob(f'{P}/runs/*_r[0-2]/log.jsonl')):
    run=f.split('/')[-2]
    for l in open(f):
        d=json.loads(l)
        if int(d.get('it',0))>=1000: continue
        m=d.get('metrics') or {}
        s=d.get('src') or ''
        sp=os.path.join(P,s) if s and os.path.exists(os.path.join(P,s)) else (os.path.join(os.path.dirname(f),'code',os.path.basename(s)) if s else '')
        pj=sp[:-3]+'.panel.json' if sp else ''
        pn=json.load(open(pj)) if pj and os.path.exists(pj) else None
        A.append(dict(method=d.get('method') or run.rsplit('_r',1)[0],chain=run,rep=int(run[-1]),step=int(d['it']),operator=d.get('kind') or d.get('op') or '?',
            gen_name=d.get('name') or '',desc=d.get('desc') or '',sha=d.get('sha'),src=os.path.relpath(sp,P) if sp else None,compiled=bool(d.get('compiled')),
            inert=bool(m.get('inert',True)) if m else True,scored=bool(m),
            gain=m.get('gain'),gain_none=m.get('gain_none'),cov=m.get('cov'),covgain=m.get('covgain'),acc=m.get('acc'),late=m.get('late'),issued=m.get('issued'),
            nov=pn['nov'] if pn else None,near=pn['near'] if pn else None,canon=pn['canon'] if pn else None,
            fam=(pn['fam'].get('family') if pn else None),timing_aware=(pn['fam'].get('timing_aware') if pn else None),uses_fill=(pn['fam'].get('uses_fill') if pn else None),
            level_choice=(pn['fam'].get('level_choice') if pn else None),rule=(pn['fam'].get('deciding_rule') if pn else None),
            nearest=[r.get('nearest_prior') or r.get('closest_published') for r in pn['raw']] if pn else None,
            delta=[r.get('delta') for r in pn['raw'][:2]] if pn else None))
json.dump(A,open(f'{P}/cat/all.json','w'),indent=1)
S=[]
for m,q in QUOTA.items():
    x=[d for d in A if d['method']==m and d['compiled'] and d['scored'] and not d['inert'] and d['nov'] is not None]
    x.sort(key=lambda d:(-round(d['nov'],4),-d['gain']))
    S+=x[:q]; print(m,'eligible',len(x),'selected',len(x[:q]),'of',q)
for i,d in enumerate(S): d['id']=f'F{i+1:03d}'
json.dump(S,open(f'{P}/cat/sel.json','w'),indent=1); print('catalog entries',len(S))
