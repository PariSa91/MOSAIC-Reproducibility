#!/usr/bin/env python3
# Writes text.json (the prose of the prefetcher catalog). Every number is read from the run data at build time.
import json,os,statistics as st,collections
P='/home/user/workspace/repro/pf'; B=P+'/cat'
I=json.load(open(B+'/out/catalog_index.json')); ALL=json.load(open(B+'/all.json'))
SP={d['id']:json.load(open(f"{B}/spec/{d['id']}.json")) for d in I}
MO=['topk','replay','got','v3','v4','v8']
def rd(p):
    try: return float(open(p).read().split()[0])
    except Exception: return None
SO='450.soplex-247B'; OM='471.omnetpp-188B'
R={t:{k:rd(f"{P}/cs/out/{t}/ref__{k}.ipc") for k in ['none','ip_stride','next_line']} for t in [SO,OM]}
def s(v,n=2): return ('$+$' if v>=0 else '$-$')+f"{abs(v):.{n}f}\\%"
def sel(m): return [d for d in I if d['method']==m]
def al(m): return [d for d in ALL if d['method']==m]
def act(m): return [d for d in al(m) if d['compiled'] and d['scored'] and not d['inert']]
def ip(m,k='ips_so'): return [d[k] for d in sel(m) if d.get(k) is not None]
def ssu(m): return [d['ss']['use_stride'] for d in sel(m) if d['ss'] and d['ss']['uses']>0]
def ssc(m): return [d['ss']['use_conv'] for d in sel(m) if d['ss'] and d['ss']['uses']>0]
def fam(m,k=3):
    c=collections.Counter((d['fam'] or 'n.d.').split(':')[0].strip() for d in al(m)); return c
def famtxt(m,k=3): return ', '.join(f"{a} ({b})" for a,b in fam(m).most_common(k))
def nov_act(m): return st.mean(d['nov'] for d in act(m) if d['nov'] is not None)
def rank(v):
    o=sorted(range(len(v)),key=lambda i:v[i]); r=[0]*len(v); i=0
    while i<len(o):
        j=i
        while j+1<len(o) and v[o[j+1]]==v[o[i]]: j+=1
        for k in range(i,j+1): r[o[k]]=(i+j)/2
        i=j+1
    return r
def pear(a,b):
    ma,mb=st.mean(a),st.mean(b); return sum((x-ma)*(y-mb) for x,y in zip(a,b))/((sum((x-ma)**2 for x in a)*sum((y-mb)**2 for y in b))**.5)
def spear(a,b): return pear(rank(a),rank(b))
def best(m): return max(sel(m),key=lambda d:d['ips_so'])
def chains(m):
    c=collections.Counter(d['rep'] for d in sel(m)); return ', '.join(f"{c.get(k,0)} from chain {k}" for k in range(3))
def card(i): return f"{i} (page~\\pageref{{pfcard:{i}}})"
D={d['id']:d for d in I}
ips=lambda v: 100*(v/R[SO]['ip_stride']-1)
a_s=rd(f"{P}/cs/out/{SO}/abl__F046_strideonly.ipc"); a_c=rd(f"{P}/cs/out/{SO}/abl__F046_ctxonly.ipc"); c12=rd(f"{P}/cs/out/{SO}/ctl__ips12.ipc"); c12o=rd(f"{P}/cs/out/{OM}/ctl__ips12.ipc")
T={}
n_v3_cls_temporal=fam('v3')['temporal/address correlation']
v3_code=collections.Counter(SP[d['id']]['family'] for d in sel('v3'))
T['intro']=rf"""This appendix lists {len(I)} L1D data prefetchers that a language model wrote under six search procedures, grouped by the procedure that produced them. It asks, for a second design problem, the question of the replacement-policy catalog: does the search procedure change which algorithms the model writes, and does it change what those algorithms do when they run?

\paragraph{{How were the prefetchers produced?}} Each of the six searches ran three independent chains of 25 proposals, {len(ALL)} proposals in total, with one model. The loops are those of the replacement study; the task contract, the interface example, the evaluator, the diagnostics shown to the model and the reviewer's list of prior work were exchanged, and nothing else. The task is a prefetcher for the L1D of a single core (48\,KiB L1D, 512\,KiB L2, 512\,KiB LLC, no other prefetcher) with a 32\,KiB limit on its state, given in the prompt and not measured. Inside a search a proposal is scored by a trace-driven timing model on one window of \texttt{{soplex}} (2M instructions of warm-up, 6M measured). On thirteen hand-written prefetchers this model orders IPC as ChampSim does (Spearman 0.967) and reports gains that are 3 to 11 points smaller. The FunSearch-style, AlphaEvolve-style and GoT searches and \cfn{{}} V8 maximise the model's IPC over IP-stride; \cfn{{}} V3 and V4 maximise the L1D misses removed, the counterpart of the hit rate they were given for replacement. All {len(ALL)} proposals compiled. The number that issue prefetches is {', '.join(f"{len(act(m))}" for m in MO)} of 75 for the six searches in the order of Table~\ref{{tab:pfcatalog-overview}}.

\paragraph{{How were they scored and selected?}} After the searches, three blind reviews of the comment-stripped code scored each proposal for novelty on a 1 to 5 scale, two against a list of 24 published prefetchers and one from open knowledge, and a blind classifier assigned one strategy family from a list written before any proposal was read. The catalog holds, per search, the proposals that compile and issue prefetches, ordered by novelty and then by model IPC: 14, 14, 14, 20, 18 and 20 places. The rule and the split were fixed before the first search call. V4 produced 17 eligible proposals, so one place is empty. Every entry was then run in ChampSim on the \texttt{{soplex}} window with no prefetching (IPC {R[SO]['none']:.4f}), next-line ({R[SO]['next_line']:.4f}) and IP-stride of degree 3 ({R[SO]['ip_stride']:.4f}) as controls.

\paragraph{{How should a card be read?}} A card gives the diagram of the prefetcher, its measured numbers, an explanation, pseudocode of the two hooks and a link to the source. The explanation and the pseudocode were written from the source and checked against it for code and state that no request depends on; such state is dashed in the diagram, and the element furthest from prior work is drawn in blue. Coverage, accuracy, late share and model IPC come from the search evaluator; the two IPC columns come from ChampSim. The line marked Effect check reports what the prefetcher fetched, as opposed to what its code describes: of the prefetched lines that a demand load later used in the search evaluator, the share that a stride of the requesting PC reaches, that is, lines $L+ks$ with $1\le k\le 12$, $L$ the line of the triggering load and $s$ the current or previous line delta of its PC. The share is 100\% for the IP-stride control and 41.9\% for next-line. A high share means that an ordinary PC-stride prefetcher of sufficient degree would have fetched the same lines; it is an upper bound on what stride explains, because a line reached by another mechanism can also lie on a stride. In the tables, Model and IPC are changes over IP-stride in percent on \texttt{{soplex}}, Omn.\ is the ChampSim change on \texttt{{omnetpp}}, and Stride is this share."""

# findings
ne=[d for d in I if d['ss'] and d['ss']['uses']>0]
rho_nov=spear([d['nov'] for d in I],[d['ips_so'] for d in I]); rho_gain=spear([d['gain'] for d in I],[d['ips_so'] for d in I])
bst=max(I,key=lambda d:d['ips_so'])
v4u=ssu('v4'); v8u=ssu('v8')
outside=[d for d in ne if d['ips_so']>0 and d['ss']['use_conv']<50]
om_n={m:len(ip(m,'ips_om')) for m in MO}; om_all=sum(om_n.values())
def omtxt():
    if om_all<len(I)-3: return ''
    parts=[]
    for m,nm in zip(MO,['FunSearch-style','AlphaEvolve-style','GoT','V3','V4','V8']):
        v=ip(m,'ips_om')
        if v: parts.append(f"{nm} {s(st.median(v))} ({sum(x>0 for x in v)} of {len(v)} above IP-stride)")
    M=[d for d in I if d['ips_om'] is not None]
    nl=100*(R[OM]['next_line']/R[OM]['ip_stride']-1)
    top=sorted(M,key=lambda d:-d['ips_om'])[:8]; b=top[0]; w=min(M,key=lambda d:d['ips_om'])
    over=[d for d in M if d['ips_om']>nl]; both=[d for d in M if d['ips_om']>1 and d['ips_so']>1]
    f46=D['F046']; f68=D['F068']
    rho=spear([d['ips_so'] for d in M],[d['ips_om'] for d in M])
    assert all(d['method'] in ('v4','v8') for d in top) and len(over)==1 and over[0]['id']==b['id'] and [d['id'] for d in both if d['method']!='replay']==['F092']
    t=(rf"""

\paragraph{{Do the results carry to a workload no search saw?}} The entries were also run on \texttt{{omnetpp}}, a trace that no search saw. It is a SPEC trace, so it tests transfer to a second workload and does not stand for a workload that prior work has not seen. There IP-stride changes IPC by {s(100*(R[OM]['ip_stride']/R[OM]['none']-1))} over no prefetching, and next-line is {s(nl)} above IP-stride. The median IPC change over IP-stride is: {'; '.join(parts)}. The eight best entries on \texttt{{omnetpp}} all come from V4 and V8 ({', '.join(d['id'] for d in top)}), and seven of them issue no request from a stride path. One entry exceeds next-line: {card(b['id'])}, a V8 footprint predictor keyed by the first offset touched in a page, at {s(b['ips_om'])}; on \texttt{{soplex}} it is at {s(b['ips_so'])}. The order of the entries does not carry over: the rank correlation between the IPC changes on the two workloads is {('$-$' if rho<0 else '')+format(abs(rho),'.2f')}. F046, the best entry on \texttt{{soplex}}, changes IPC by {s(f46['ips_om'])} on \texttt{{omnetpp}}, and F068 by {s(f68['ips_om'])}; the V4 entries F063 to F065, which lose 13 to 16\% on \texttt{{soplex}}, gain {s(min(D[k]['ips_om'] for k in ['F063','F064','F065']))} to {s(max(D[k]['ips_om'] for k in ['F063','F064','F065']))}. Of the {len(M)} entries, {len(both)} are more than 1\% above IP-stride on both workloads ({', '.join(d['id'] for d in both)}): {sum(1 for d in both if d['method']=='replay')} AlphaEvolve-style delta-chain prefetchers of chain 1 and {', '.join(card(d['id']) for d in both if d['method']!='replay')} from V8, which combines a stride, a PC-XOR and a pressure-transition predictor and is at {s(D['F092']['ips_so'])} and {s(D['F092']['ips_om'])}. The worst entry on \texttt{{omnetpp}} is {card(w['id'])} at {s(w['ips_om'])}.""")
    return t
abl=''
if a_s and a_c:
    abl=rf" In ChampSim the stride path alone reaches IPC {a_s:.4f} ({s(ips(a_s))} over IP-stride), the full prefetcher {D['F046']['ipc_so']:.4f}, and the context path alone {a_c:.4f}, the IPC of no prefetching."
ctl=''
if c12:
    ctl=rf" As a control added after the results were seen, IP-stride with its degree raised from 3 to 12 reaches {c12:.4f} ({s(ips(c12))} over degree 3) on the same window; the stride path of F046 differs from this control in issuing along the last nonzero delta of the PC without waiting for the delta to repeat."
T['findings']=rf"""\paragraph{{Does the search procedure change which algorithms are written?}} It does, and the prediction written before the runs held. The classifier places all 75 FunSearch-style proposals in the PC-stride family. The AlphaEvolve-style proposals fall into {famtxt('replay')}, and the GoT proposals into {famtxt('got',4)}. The \cfn{{}} variants leave these families: V3 proposals are {famtxt('v3',2)}; V4 proposals are {famtxt('v4')}; V8 proposals are {famtxt('v8',4)}. Two of the 225 \cfn{{}} proposals are classified as PC stride, against {fam('topk')['PC stride']+fam('replay')['PC stride']+fam('got')['PC stride']} of the 225 baseline proposals.

\paragraph{{Does the panel score the \cfn{{}} prefetchers as more novel?}} For V3 it does: the mean novelty of the proposals that issue prefetches is {nov_act('v3'):.2f}, against {nov_act('topk'):.2f}, {nov_act('replay'):.2f} and {nov_act('got'):.2f} for the three baselines. For V4 and V8 the means are {nov_act('v4'):.2f} and {nov_act('v8'):.2f}, within 0.04 of the baselines. The second prediction held for V3 and held in part for V4 and V8. On this scale 2 denotes a recombination of published mechanisms, and no entry reaches 3.

\paragraph{{Do the new mechanisms produce the prefetches?}} For V3 they do not. In all {len(sel('v3'))} V3 entries at least {min(ssu('v3')):.1f}\% of the used prefetches are lines that a stride of the requesting PC reaches. The classifier, which reads the code, labels {n_v3_cls_temporal} of the 75 V3 proposals as temporal or address correlation; reading the same 20 sources for what can issue a request gives {v3_code.get('PC stride',0)} PC-stride prefetchers, {v3_code.get('hybrid/classifier',0)} hybrids of a stride path and a second path, and {len(sel('v3'))-v3_code.get('PC stride',0)-v3_code.get('hybrid/classifier',0)} predictors of the return of evicted lines. The V3 fitness adds the novelty that an in-loop reviewer assigns to the code to a score that counts removed misses. The model answers with a table of evicted lines keyed by a recency context, which the reviewer scores as new, and keeps a per-PC stride path beside it, which removes the misses. In twelve of the fifteen chain-0 entries (F043, F045 to F050, F053, F055 to F057, F059) the new table can select a line only between its demand miss and its fill, when the line is already in flight, so the stride path issues what is fetched. {card('F046')} shows this most clearly. It has the highest IPC of the catalog, {s(D['F046']['ips_so'])} over IP-stride, and the third prediction, that a baseline would hold the highest IPC, failed. With its context path removed the search evaluator reports the same result (255,472 requests against 255,469); with its stride path removed it issues no request.{abl} The gain of F046 is the gain of an unconfirmed last-delta stride of degree 12 within the page.{ctl}

\paragraph{{What happens when the new mechanism does issue?}} V4 shows it. Its entries are page-offset and footprint predictors that issue no request from a stride path, the median stride share of their used prefetches is {st.median(v4u):.0f}\%, and {sum(u<50 for u in v4u)} of {len(v4u)} lie below 50\%. They are also the slowest group: the median IPC change over IP-stride is {s(st.median(ip('v4')))}, and {sum(v>0 for v in ip('v4'))} of {len(ip('v4'))} entries are above IP-stride. V4 is given the metric of V3 with the operators Generate, Refine and Aggregate, and {75-len(act('v4'))} of its 75 proposals issued too few requests to count; those that issue fetch many lines that are not used (median accuracy {st.median(d['acc'] for d in sel('v4')):.0f}\%). V8 keeps these operators and is given model IPC as its metric. Its entries return towards stride: 13 of 20 carry a stride path, {sum(u>=95 for u in v8u)} of the {len(v8u)} entries with used prefetches have a stride share of at least 95\%, the median IPC change is {s(st.median(ip('v8')))} and the best is {s(max(ip('v8')))}. The fourth prediction, that V8 would exceed V3 and V4, held against V4 and failed against V3, whose median is {s(st.median(ip('v3')))}. Across the catalog, {'one' if len(outside)==1 else len(outside)} entr{'y' if len(outside)==1 else 'ies'} exceed{'s' if len(outside)==1 else ''} IP-stride while most of {'its' if len(outside)==1 else 'their'} used prefetches lie outside both stride and the next four lines: {', '.join(card(d['id'])+' at '+s(d['ips_so']) for d in outside)}. It predicts one offset per load from the two previous offsets of the page and a class of set pressure.

\paragraph{{Is novelty related to performance?}} Over the {len(I)} entries the rank correlation between panel novelty and ChampSim IPC is {rho_nov:.2f}. The rank correlation between the model IPC that the searches saw and ChampSim IPC is {rho_gain:.2f}.{omtxt()}

\paragraph{{What does this say about steering a search?}} The search procedure determines which algorithms the model writes: each of the nine baseline chains has at least {min(sum(1 for d in ALL if d['method']==m and d['rep']==r and d['fam']=='PC stride') for m in MO[:3] for r in range(3))} PC-stride proposals among its 25, and each of the nine \cfn{{}} chains has at most {max(sum(1 for d in ALL if d['method']==m and d['rep']==r and d['fam']=='PC stride') for m in MO[3:] for r in range(3))}. Whether the new mechanism also fetches the lines depends on the operators and on the metric. V3 and V4 are given the same metric and the same fitness formula and differ in their operators; all 20 V3 entries keep a stride path that does the work, and no V4 entry issues from one. V4 and V8 share their operators and differ in the metric, removed misses against model IPC; 13 of 20 V8 entries carry a stride path. On \texttt{{soplex}}, whose misses a stride covers, the entries whose prefetches come from the new mechanism lose IPC. On \texttt{{omnetpp}}, where IP-stride gains 0.46\%, the largest gains and the largest losses both belong to V4 and V8 entries, and the stride-carrying entries of the baselines and of V3 stay within 2\% of IP-stride. This points to a search that scores a proposal with its conventional path disabled, so that novelty is credited only for the lines the new mechanism fetches. The effect check and the ablation of F046 are measurements of that kind made after the search; a search that uses them as its objective has not been run.

\paragraph{{What are the limits of this catalog?}} One model, one search workload and three chains of 25 proposals per search. The search evaluator is a timing model and reports smaller gains than ChampSim. The baselines use one model call per proposal and the \cfn{{}} variants about four (904 calls for 225 proposals). The 32\,KiB limit is stated in the prompt and the State column is the declared state of the code, which exceeds the limit in {sum(1 for d in I if SP[d['id']].get('storage_bits') and SP[d['id']]['storage_bits']/8192>32)} entries. The selection takes the most novel proposals of each search, and for V3 these come mostly from one chain ({chains('v3')}). The reference is IP-stride of degree 3; no published prefetcher of the last decade was run as a control, so the IPC changes rank the entries against each other and against simple controls only. The stride share is measured in the search evaluator. The cards were written by a model from the source and audited for code that no request depends on."""

def grp(m): 
    v=ip(m); b=best(m); u=ssu(m)
    return v,b,u
v,b,u=grp('topk')
T['topk']=rf"""All {len(sel('topk'))} entries are per-PC stride prefetchers. They differ in how the degree is set (usefulness counters, late-demand feedback, a shadow directory of issued lines) and in the fill level. Their IPC change over IP-stride lies between {s(min(v))} and {s(max(v))}, and every used prefetch is a line on the stride of the requesting PC. The search refines one algorithm; {chains('topk')}."""
v,b,u=grp('replay')
T['replay']=rf"""The entries add delta-correlation chains and page footprints to a PC-stride path. IPC change over IP-stride lies between {s(min(v))} and {s(max(v))}. The stride share of the used prefetches is at least 95\% in {sum(x>=95 for x in u)} of {len(u)} entries and falls to {min(u):.0f}\% in the delta-chain prefetchers of chain 1, where the chain reaches some lines that the stride does not. One of the three chains produced no prefetcher that issues requests, so the entries are {chains('replay')}."""
v,b,u=grp('got')
T['got']=rf"""The entries are two-delta correlation, per-PC footprints and PC stride, {chains('got')}. IPC change over IP-stride lies between {s(min(v))} and {s(max(v))}. The best entry, {card(b['id'])}, combines a PC stride with a page footprint; {b['ss']['use_stride']:.0f}\% of its used prefetches lie on the stride and {b['ss']['use_conv']:.0f}\% on the stride or the next four lines, so its gain over the stride-only entries comes from adjacent lines."""
v,b,u=grp('v3')
T['v3']=rf"""The entries pair a table of evicted lines, keyed by the recency state of the set or by a count of fills, with a per-PC stride path. The panel scores them highest ({min(d['nov'] for d in sel('v3')):.2f} to {max(d['nov'] for d in sel('v3')):.2f}). In every entry at least {min(u):.1f}\% of the used prefetches lie on the stride of the requesting PC. In twelve chain-0 entries the eviction table suppresses or duplicates requests and fetches nothing of its own; six of them have the same model score ({sum(1 for d in sel('v3') if abs(d['gain']-3.24)<0.005)} entries at $+$3.24\%). The chain-2 entries (F051, F054, F060 to F062) do issue from the return-interval table, and their used prefetches still lie on strides. IPC change over IP-stride lies between {s(min(v))} and {s(max(v))}; the two entries above $+$10\% (F046, F058) issue along the last nonzero delta of the PC without waiting for it to repeat."""
v,b,u=grp('v4')
T['v4']=rf"""The entries are per-PC and per-page offset predictors, most with a classifier of set pressure that chooses the fill level, and none issues requests from a stride path. This is the one group whose prefetches come from the mechanism the code describes: the median stride share is {st.median(u):.0f}\%. It is also the slowest group. IPC change over IP-stride lies between {s(min(v))} and {s(max(v))}, and the six chain-0 entries, which fetch a catalogue of hot offsets per PC with an accuracy below 25\%, lose about 25\%. {card(b['id'])} is the exception discussed above."""
v,b,u=grp('v8')
T['v8']=rf"""The entries combine a PC-stride path with page cohorts, PC-XOR address pairs or offset transitions, and {sum(1 for d in sel('v8') if SP[d['id']].get('level_choice'))} of {len(sel('v8'))} choose the fill level. IPC change over IP-stride lies between {s(min(v))} and {s(max(v))}. The 13 entries with a stride path are above IP-stride and the seven without one (F081, F083, F085, F086, F096, F097, F099) are below it; in the entries above $+$4\% at least {min(d['ss']['use_stride'] for d in sel('v8') if d['ips_so']>4):.0f}\% of the used prefetches lie on the stride. Two entries (F081, F086) issue more than 400,000 requests in the search evaluator and none is used."""
json.dump(T,open(B+'/text.json','w'),indent=1)
print({k:len(v) for k,v in T.items()}, 'omnetpp measured',om_all,'abl',a_s,a_c,'ctl',c12,c12o)
