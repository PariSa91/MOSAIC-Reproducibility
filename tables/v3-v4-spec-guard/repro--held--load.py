import gzip,json,glob,collections,re,os
def rows(pat):
    R=[]
    for f in sorted(glob.glob(pat)):
        op=gzip.open if f.endswith('.gz') else open
        R+=[json.loads(l) for l in op(f,'rt') if l.strip()]
    return R
def table(pat):
    T=collections.defaultdict(dict)   # src -> w -> (total,demand)
    for r in rows(pat):
        if r.get('hr'): T[r['src']][r['w']]=(r['hr'][0],r['hr'][1])
    return T
NS=os.environ.get('HS','ns')=='ns'        # held-out set: 'ns' = non-SPEC (Ligra, PARSEC, CVP); 'spec' = SPEC CPU2006 traces
SUF='_ns' if NS else ''
if NS:
    G=table('held/ns_sel_*.jsonl.gz'); LRU=dict(G['baselines/lru.cc'])
    ACC={}
    for r in rows('held/ns_sel_*.jsonl.gz'):
        if r['src']=='baselines/lru.cc' and r.get('hr'): ACC[r['w']]=r['hr'][2]
    MISS={w:ACC[w]*(1-LRU[w][0]/100) for w in LRU}
    SHORT={'cvp_int_76','cvp_int_422','cvp_int_554','cvp_int_759'}   # fewer than 20M measured instructions (18.98M, 2.28M, 2.28M, 2.28M)
    NOFILL={w for w in LRU if MISS[w]<32768}|SHORT     # exclusion rule fixed before any result: cache never turns over under LRU, or window under 20M instructions
    HELDFILES=['ns_sel','ns_all']
else:
    G=table('held/t2_base_g_?.jsonl.gz')
    LRU=dict(G['baselines/lru.cc'])            # held-out LRU, full precision
    NOFILL={'403.gcc-16B'}
    HELDFILES=['t2_base','t2_base_g','t1_base','v3_t2','v3_t1','v4_t2','v4_t1']
HELD=[w for w in sorted(LRU) if w not in NOFILL]
SUITE=lambda w: w.split('_')[0] if NS else 'spec'
def merged(files):
    T=collections.defaultdict(dict)
    for f in files:
        for k,v in table(f'held/{f}_*.jsonl.gz').items(): T[k].update(v)
    return T
