import json,glob,os
for m in ['v3','v4','v8']:
  for r in '012':
    p=f'runs/{m}_r{r}/log.jsonl'
    if not os.path.exists(p): print(m,r,'-'); continue
    L=[json.loads(l) for l in open(p)]; P=[x for x in L if x['it']<1000]
    ok=[x for x in L if x.get('metrics') and x.get('compiled') and not x.get('inert')]
    bg=max([x['metrics']['gain'] for x in ok],default=None); bc=max([x['metrics']['covgain'] for x in ok],default=None)
    bR=max([x['R'] for x in ok if x.get('R') is not None],default=None)
    nc=len(glob.glob(f'runs/{m}_r{r}/calls/*.json'))
    print(f"{m} r{r}: props {len(P)} compiled {sum(1 for x in P if x.get('compiled'))} inert {sum(1 for x in P if x.get('inert'))} tuned {len(L)-len(P)} | best R {bR and round(bR,2)} gain {bg and round(bg,2)} covgain {bc and round(bc,2)} | calls {nc}")
