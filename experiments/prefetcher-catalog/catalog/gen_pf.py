#!/usr/bin/env python3
# Builds prefetcher_catalog.tex from sel.json + spec/*.json + ChampSim IPC files. One card per prefetcher.
import json,os,re,statistics as st,collections,glob
from helpers_pf import esc,sgn,pline,wrapb
P='/home/user/workspace/repro/pf'; B=P+'/cat'
S=json.load(open(f'{B}/sel.json')); ALL=json.load(open(f'{B}/all.json'))
MO=['topk','replay','got','v3','v4','v8']
SLUG={'topk':'funsearch_style','replay':'alphaevolve_style','got':'got','v3':'mosaic_v3','v4':'mosaic_v4','v8':'mosaic_v8'}
DISP={'topk':'FunSearch-style','replay':'AlphaEvolve-style','got':'GoT','v3':'MOSAIC V3','v4':'MOSAIC V4 (hybrid)','v8':'MOSAIC V8 (IPC-aware hybrid)'}
SHORT={'topk':'FunSearch-style','replay':'AlphaEvolve-style','got':'GoT','v3':'MOSAIC V3','v4':'MOSAIC V4','v8':'MOSAIC V8'}
OPN={'topk':'top-$k$ edit','replay':'replay edit','start':'start','explore':'explore','exploit':'exploit','crossover':'crossover','Generate':'Generate','Refine':'Refine','Aggregate':'Aggregate'}
def opn(o): return OPN.get(o,esc(o))
def ipcfile(d,tag): return f"{P}/cs/out/{tag}/{d['chain']}__{os.path.basename(d['src'])[:-3]}.ipc"
def rd(p):
    try: return float(open(p).read().split()[0])
    except Exception: return None
SS=json.load(open(f'{P}/attr/stride_share.json')) if os.path.exists(f'{P}/attr/stride_share.json') else {}
def ablipc(n):
    v=rd(f"{P}/cs/out/450.soplex-247B/abl__{n}.ipc"); r=rd(f"{P}/cs/out/450.soplex-247B/ref__ip_stride.ipc")
    return (v,100*(v/r-1)) if v and r else None
def abl_text(i):
    if i!='F046': return ''
    t=(" \\textbf{Ablation:} with the context-record path removed, the search evaluator reports the same result (model IPC $+$8.98\\%, 255,472 requests against 255,469); "
       "with the stride path removed, the prefetcher issues no request.")
    a=ablipc('F046_strideonly'); b=ablipc('F046_ctxonly'); rn=rd(f"{P}/cs/out/450.soplex-247B/ref__none.ipc")
    if a and b: t+=f" In ChampSim the stride path alone reaches IPC {a[0]:.4f} ({pct(a[1])} against IP-stride) and the context-record path alone {b[0]:.4f} ({pct(b[1])}; no prefetching gives {rn:.4f})."
    return t
def ss_text(d):
    e=d.get('ss')
    if not e or 'uses' not in e: return ''
    if e['uses']==0: return " \\textbf{Effect check:} in the search evaluator no prefetched line was used by a demand load before it left the cache."
    return (f" \\textbf{{Effect check:}} in the search evaluator, {e['uses']:,} prefetched lines were used by a demand load; "
            f"{e['use_stride']:.1f}\\% of them are lines that a stride of the requesting PC reaches, and {e['use_conv']:.1f}\\% are reached by that stride or by the next four lines.")
REF={}
for tag in ['450.soplex-247B','471.omnetpp-188B']:
    REF[tag]={k:rd(f"{P}/cs/out/{tag}/ref__{k}.ipc") for k in ['none','ip_stride','next_line']}
for d in S:
    d['repo_path']=f"prefetchers/{SLUG[d['method']]}/chain{d['rep']}/{d['id']}_{os.path.basename(d['src'])}"
    for tag,k in [('450.soplex-247B','so'),('471.omnetpp-188B','om')]:
        v=rd(ipcfile(d,tag)); r=REF[tag]
        d['ipc_'+k]=v
        d['ips_'+k]=round(100*(v/r['ip_stride']-1),2) if v and r['ip_stride'] else None
        d['non_'+k]=round(100*(v/r['none']-1),2) if v and r['none'] else None
        d['fail_'+k]=os.path.exists(ipcfile(d,tag)[:-4]+'.fail')
    d['ss']=SS.get(d['id'])
    p=f"{B}/spec/{d['id']}.json"
    d['spec']=json.load(open(p)) if os.path.exists(p) else None
def listing(spec):
    pc=spec['pseudocode']; n=[0]
    def block(head,lines):
        o=[]
        def ln(ind,t):
            n[0]+=1; o.append(f"\\pcl{{{n[0]}}}{{{ind}}}{{{t}}}")
        ln(0,head)
        for l in lines:
            if not l.strip(): continue
            i,t=pline(l); ln(i+1,t)
        ln(0,'\\textbf{end procedure}')
        return '\n'.join(o)
    L=block('\\textbf{procedure} \\textsc{Operate}(\\textit{addr}, \\textit{pc}, \\textit{hit}, \\textit{useful})',pc['operate'])
    R=block('\\textbf{procedure} \\textsc{Fill}(\\textit{addr}, \\textit{set}, \\textit{way}, \\textit{is\\_prefetch}, \\textit{evicted})',pc['fill'])
    stt=esc(pc.get('state') or '')
    return ("\\par\\smallskip\\noindent\\rule{\\linewidth}{0.6pt}\\par\\nointerlineskip\\vspace{2pt}\n"
            +(f"{{\\scriptsize\\noindent State: {stt}\\par}}\\vspace{{1pt}}\n" if stt else '')
            +"\\noindent\\begin{minipage}[t]{0.56\\linewidth}\\pcfont\n"+L+"\n\\end{minipage}\\hfill\\begin{minipage}[t]{0.41\\linewidth}\\pcfont\n"+R+"\n\\end{minipage}\n"
            +"\\par\\nointerlineskip\\vspace{3pt}\\noindent\\rule{\\linewidth}{0.6pt}\\par\n")
W=13.6
def diagram(spec):
    ss=spec['structures'][:4]; n=len(ss); gap=0.3
    cw=min((W-(n-1)*gap)/n,5.6); tot=n*cw+(n-1)*gap; x0=(W-tot)/2
    xs=[x0+cw/2+i*(cw+gap) for i in range(n)]
    T=["\\begin{tikzpicture}[x=1cm,y=1cm,execute at begin node={\\hyphenpenalty=10000 \\exhyphenpenalty=10000 }]"]
    inp=', '.join(esc(i) for i in spec.get('inputs',[])) or 'none'
    T.append(f"\\node[cblk,minimum width={W}cm,text width={W-0.4}cm,align=center] (acc) at ({W/2},0) {{\\textbf{{L1D load and fill events}}\\quad inputs used: {inp}}};")
    un=[]
    for i,(s,x) in enumerate(zip(ss,xs)):
        if s.get('update'):
            T.append(f"\\node[cthin,anchor=north,text width={cw-0.35:.2f}cm,align=left] (u{i}) at ({x:.2f},-0.62) {{{wrapb(s['update'])}}};")
            T.append(f"\\draw[car] (acc.south-|u{i}.north) -- (u{i}.north);"); un.append(f"(u{i})")
        else:
            T.append(f"\\coordinate (u{i}) at ({x:.2f},-0.62);")
    T.append("\\node[fit="+(''.join(un) if un else '(acc)')+",inner sep=0pt] (U) {};")
    sn=[]
    for i,(s,x) in enumerate(zip(ss,xs)):
        live=bool(s.get('read_at_decision',True)); nov=bool(s.get('novel'))
        sty='cst'+(',cnov' if nov else '')+('' if live else ',cdead')
        scope={'table':'indexed table','history':'history','global':'registers'}.get(s['kind'],s['kind'])
        name=f"\\textbf{{{esc(s['name'])}}} ({scope})"
        brk=lambda z: z.replace('/','/\\allowbreak ').replace('+','+\\allowbreak ').replace(')(',')\\allowbreak (')
        fields=' $\\cdot$ '.join(brk(esc(f)) for f in s.get('fields',[])) or '--'
        foot=brk(esc(s.get('size') or '')+((' ; index: '+esc(s['index'])) if s.get('index') else ''))
        if s['kind']=='table':
            body=("rectangle split,rectangle split parts=5,rectangle split part fill={white,white,black!16,white,white},rectangle split empty part height=1.1mm")
            txt=f"{name}\\nodepart{{two}}\\nodepart{{three}}\\hyphenchar\\font=-1 {fields}\\nodepart{{four}}\\nodepart{{five}}{{\\cfoot {foot}}}"
        else:
            body=("rectangle split,rectangle split parts=3,rectangle split part fill={white,black!7,white}")
            txt=f"{name}\\nodepart{{two}}\\hyphenchar\\font=-1 {fields}\\nodepart{{three}}{{\\cfoot {foot}}}"
        T.append(f"\\node[{sty},{body},anchor=north,text width={cw-0.35:.2f}cm,align=center] (s{i}) at ([yshift=-4.3mm]{x:.2f},0|-U.south) {{{txt}}};")
        if s.get('update'): T.append(f"\\draw[car{'' if live else ',cdeadar'}] (u{i}.south) -- (s{i}.north);")
        sn.append(f"(s{i})")
    T.append("\\node[fit="+''.join(sn)+",inner sep=0pt] (S) {};")
    steps='\\\\ '.join(f"{k+1}.~{esc(v)}" for k,v in enumerate(spec['decision'][:4]))
    T.append(f"\\node[cblk,anchor=north,text width={W-0.4}cm,align=left] (v) at ([yshift=-4.3mm]{W/2},0|-S.south) {{\\textbf{{Prefetch decision on a load}}\\\\ {steps}}};")
    for i,s in enumerate(ss):
        if s.get('read_at_decision',True): T.append(f"\\draw[car] (s{i}.south) -- (s{i}.south|-v.north);")
    T.append(f"\\node[cblk,anchor=north east] (vic) at ([yshift=-3.8mm]v.south east) {{requests: {esc(spec.get('degree') or 'n.d.')}}};")
    T.append("\\draw[car] (vic.north|-v.south) -- (vic.north);")
    if spec.get('throttle'):
        T.append(f"\\node[cblk,anchor=north west,text width={W-6.4}cm,align=left] (byp) at ([yshift=-3.8mm]v.south west) {{\\textbf{{Throttle}}: {esc(spec['throttle'])}}};")
        T.append("\\draw[car] ([xshift=8mm]byp.north west|-v.south) -- ([xshift=8mm]byp.north west);")
    T.append("\\end{tikzpicture}")
    return '\n'.join(T)
CANON=[('Triangel','Triangel (ISCA 2024)'),('Triage','Triage (MICRO 2019)'),('IPCP','IPCP (ISCA 2020)'),('Instruction pointer classifier','IPCP (ISCA 2020)'),('Berti','Berti (MICRO 2022)'),('Pythia','Pythia (MICRO 2021)'),
       ('MLOP','MLOP (DPC-3 2019)'),('Multi-lookahead','MLOP (DPC-3 2019)'),('DSPatch','DSPatch (MICRO 2019)'),('Bingo','Bingo (HPCA 2019)'),('Domino','Domino (HPCA 2018)'),
       ('PPF','PPF (ISCA 2019)'),('perceptron filter','PPF (ISCA 2019)'),('SPP','SPP (MICRO 2016)'),('Signature path','SPP (MICRO 2016)'),('BOP','BOP (HPCA 2016)'),('Best-offset','BOP (HPCA 2016)'),('Best offset','BOP (HPCA 2016)'),
       ('VLDP','VLDP (MICRO 2015)'),('Variable length delta','VLDP (MICRO 2015)'),('IMP','IMP (MICRO 2015)'),('Indirect memory','IMP (MICRO 2015)'),('Sandbox','Sandbox (HPCA 2014)'),
       ('ISB','ISB (MICRO 2013)'),('Irregular stream','ISB (MICRO 2013)'),('STMS','STMS (HPCA 2009)'),('temporal memory streaming','STMS (HPCA 2009)'),('AMPM','AMPM (ICS 2009)'),('Access map','AMPM (ICS 2009)'),
       ('FDP','FDP (HPCA 2007)'),('Feedback-directed','FDP (HPCA 2007)'),('Feedback directed','FDP (HPCA 2007)'),('SMS','SMS (ISCA 2006)'),('Spatial Memory Streaming','SMS (ISCA 2006)'),
       ('GHB','GHB (HPCA 2004)'),('delta correlation','GHB (HPCA 2004)'),('Content-directed','CDP (ASPLOS 2002)'),('Markov','Markov (ISCA 1997)'),
       ('Stream buffer','Stream buffers (ISCA 1990)'),('IP-stride','Stride RPT (ASPLOS 1992)'),('reference prediction','Stride RPT (ASPLOS 1992)'),('Stride','Stride RPT (ASPLOS 1992)'),('stride','Stride RPT (ASPLOS 1992)'),
       ('Next-line','Next-line (Computer 1978)'),('next-line','Next-line (Computer 1978)'),('sequential','Next-line (Computer 1978)')]
def nearest1(t):
    if not t: return None
    best=None
    for k,v in CANON:
        i=t.find(k)
        if i>=0 and (best is None or i<best[0]): best=(i,v)
    return best[1] if best else None
def nearest(d):
    v=[nearest1(t) for t in (d.get('nearest') or [])[:2]]; v=[x for x in v if x]
    if not v: return '--'
    c=collections.Counter(v).most_common(1)[0][0]
    return c
def famname(f):
    f=(f or 'n.d.').strip()
    return f.split(':',1)[1].strip() if f.startswith('other') and ':' in f else f
def pct(v,n=2): return (sgn(v,n)+'\\%') if v is not None else 'n.m.'
def card(d):
    sp=d['spec']; o=[]
    title=esc(sp['title']) if sp else esc(d['gen_name'])
    o.append("\\cardstart\\begin{lrbox}{\\cardbox}\\begin{minipage}{\\linewidth}")
    o.append(f"\\cardhead{{{d['id']}}}{{{title}}}")
    flags=[n for k,n in [('timing_aware','timing-aware'),('uses_fill','uses fill events'),('level_choice','chooses fill level')] if (sp or d).get(k)]
    o.append(f"{{\\footnotesize\\noindent Search: {esc(DISP[d['method']])}, operator {opn(d['operator'])}, chain {d['rep']}, step {d['step']}. Name given by the model: {esc(d['gen_name'])}. Strategy family (blind classifier): {esc(famname(d['fam']))}"+(f"; {', '.join(flags)}" if flags else '')+".\\par}")
    bits=sp.get('storage_bits') if sp else None
    kib=(f"{bits/8192:.1f} KiB" if isinstance(bits,(int,float)) and bits else 'n.d.')
    ipc=pct(d['ips_so']) if d['ipc_so'] else ('failed' if d['fail_so'] else 'n.m.')
    ipn=pct(d['non_so']) if d['ipc_so'] else ('failed' if d['fail_so'] else 'n.m.')
    o.append("\\par\\vspace{3pt}\\noindent{\\footnotesize\\setlength{\\tabcolsep}{2.6pt}\\begin{tabular*}{\\linewidth}{@{\\extracolsep{\\fill}}lllllllll@{}}\\toprule\n"
             "Novelty & Nearest prior work & Coverage & Accuracy & Late & Model & IPC & IPC vs none & State in code\\\\\\midrule\n"
             f"{d['nov']:.2f} & {nearest(d)} & {d['cov']:.1f}\\% & {d['acc']:.1f}\\% & {d['late']:.1f}\\% & {pct(d['gain'],1)} & {ipc} & {ipn} & {kib}\\\\\\bottomrule\\end{{tabular*}}}}\\par")
    if sp: o.append("\\vspace{6pt}\\noindent\\centerline{"+diagram(sp)+"}")
    o.append("\\par\\vspace{5pt}")
    if sp:
        txt=esc(sp['summary'])
        if sp.get('novel_element'): txt+=' \\textbf{Element furthest from prior work:} '+esc(sp['novel_element'])
        notes=[esc(x) for x in (sp.get('inert') or [])]; bugs=[esc(x) for x in (sp.get('bugs') or [])]
        if notes: txt+=' \\textbf{Code or state with no effect on the requests:} '+' '.join(x.rstrip('.')+'.' for x in notes[:3])
        if bugs: txt+=' \\textbf{Coding errors in the generated source:} '+' '.join(x.rstrip('.')+'.' for x in bugs[:3])
        txt+=ss_text(d)+abl_text(d['id'])
        if d['ipc_om']: txt+=f" \\textbf{{Second workload:}} on \\texttt{{omnetpp}}, which no search saw, IPC is {pct(d['ips_om'])} against IP-stride and {pct(d['non_om'])} against no prefetching."
        o.append("{\\small\\noindent "+txt+"\\par}")
        o.append(listing(sp))
    o.append(f"{{\\footnotesize\\noindent Source: \\href{{\\prefetchrepo/{d['repo_path']}}}{{\\nolinkurl{{{d['repo_path']}}}}}\\par}}")
    o.append(f"\\end{{minipage}}\\end{{lrbox}}\\pfcardput{{{d['id']}}}")
    return '\n'.join(o)
PRE=r"""% Catalog of generated prefetchers. Built by gen_pf.py from the per-prefetcher cards; do not edit by hand.
% Requires: tikz (libraries arrows.meta, positioning, calc, fit, shapes.multipart), booktabs, xcolor, hyperref, amsmath, amssymb.
\providecommand{\prefetchrepo}{%%REPO%%}% base URL of the prefetcher sources
\providecommand{\cfn}{\textsc{MOSAIC}}
\definecolor{cataccent}{HTML}{1F4E9C}
\tikzset{
  cblk/.style={draw,line width=0.9pt,inner sep=2.6pt,font=\sffamily\scriptsize},
  cthin/.style={draw,line width=0.45pt,inner sep=2.2pt,font=\sffamily\fontsize{6.2}{7.2}\selectfont},
  cst/.style={draw,line width=0.9pt,inner sep=2.4pt,font=\sffamily\scriptsize},
  cnov/.style={draw=cataccent,line width=1.3pt},
  cdead/.style={dashed,draw=black!55,text=black!55},
  car/.style={-{Latex[length=1.9mm,width=1.6mm]},line width=0.9pt},
  cdeadar/.style={dashed,draw=black!55}
}
\providecommand{\cfoot}{\fontsize{5.6}{6.4}\selectfont}
\providecommand{\pcfont}{\fontsize{7}{8.3}\selectfont}
\providecommand{\pcl}[3]{\noindent\raggedright\hangindent=\dimexpr 1.9em+#2\dimexpr 0.9em\relax\relax\hangafter=1\makebox[1.3em][r]{\fontsize{5.5}{6}\selectfont #1:}\hspace{0.6em}\hspace{#2\dimexpr 0.9em\relax}#3\par}
\providecommand{\cardstart}{\clearpage}
\ifdefined\cardbox\else\newsavebox{\cardbox}\fi
\providecommand{\pfcardput}[1]{\typeout{CARDHT #1 \the\dimexpr\ht\cardbox+\dp\cardbox\relax}\phantomsection\label{pfcard:#1}\noindent\ifdim\dimexpr\ht\cardbox+\dp\cardbox\relax>0.965\textheight\makebox[\linewidth][c]{\resizebox*{!}{0.965\textheight}{\usebox{\cardbox}}}\else\usebox{\cardbox}\fi\par}
\providecommand{\cardhead}[2]{\noindent\rule{\linewidth}{1pt}\par\vspace{1pt}\noindent{\large\bfseries\sffamily #1\quad #2}\par\vspace{1pt}}
"""
def med(v): return st.median(v) if v else None
def fams(x,k=3):
    c=collections.Counter(famname(d['fam']) for d in x)
    return ', '.join(f"{esc(a)} ({b})" for a,b in c.most_common(k))
def ipcs(x,k='ips_so'): return [d[k] for d in x if d.get(k) is not None]
def kibs(x): return [d['spec']['storage_bits']/8192 for d in x if d['spec'] and isinstance(d['spec'].get('storage_bits'),(int,float)) and d['spec']['storage_bits']]
def unused(d): return bool(d['spec'] and (d['spec'].get('inert') or any(not s.get('read_at_decision',True) for s in d['spec']['structures'])))
def overview():
    rows=[]
    for m in MO:
        x=[d for d in S if d['method']==m]; a=[d for d in ALL if d['method']==m]
        if not a: continue
        ne=sum(1 for d in a if d['compiled'] and d['scored'] and not d['inert'])
        if not x:
            rows.append(f"{esc(SHORT[m])} & {len(a)} & {ne} & 0 & -- & -- & -- & -- & -- & -- & -- & -- & -- & -- & -- \\\\"); continue
        ip=ipcs(x); kb=kibs(x)
        rows.append(f"{esc(SHORT[m])} & {len(a)} & {ne} & {len(x)} & {min(d['nov'] for d in x):.2f}--{max(d['nov'] for d in x):.2f} & \\raggedright {fams(x,2)} & {sgn(med([d['gain'] for d in x]))} & "
                    +((sgn(med(ip),1)+f" ({len(ip)})") if ip else 'n.m.')+" & "+(sgn(max(ip),1) if ip else 'n.m.')+" & "+(sgn(med(ipcs(x,'ips_om')),2) if ipcs(x,'ips_om') else 'n.m.')+" & "+(sgn(max(ipcs(x,'ips_om')),1) if ipcs(x,'ips_om') else 'n.m.')+f" & {med([d['ss']['use_stride'] for d in x if d.get('ss') and d['ss'].get('uses')]):.0f} & {(f'{med(kb):.0f}' if kb else 'n.d.')} & {sum(unused(d) for d in x)} & {sum(1 for d in x if d['spec'] and d['spec'].get('bugs'))} \\\\")
    return rows
def ssv(d):
    e=d.get('ss')
    return f"{e['use_stride']:.0f}" if e and e.get('uses') else '--'
def gtable(m,x):
    r=[]
    for d in x:
        sp=d['spec']; kb=f"{sp['storage_bits']/8192:.1f}" if sp and sp.get('storage_bits') else 'n.d.'
        ipc=sgn(d['ips_so'],2) if d['ipc_so'] else ('failed' if d['fail_so'] else 'n.m.')
        r.append(f"{d['id']} & \\raggedright {esc(sp['title']) if sp else esc(d['gen_name'][:60])} & \\raggedright {esc(famname(d['fam']))} & {opn(d['operator'])} & {d['rep']}/{d['step']} & {d['nov']:.2f} & {d['cov']:.0f} & {d['acc']:.0f} & {sgn(d['gain'])} & {ipc} & {(sgn(d['ips_om'],2) if d['ips_om'] is not None else 'n.m.')} & {ssv(d)} & {kb} & \\pageref{{pfcard:{d['id']}}} \\\\")
    return ("\\begin{table}[h]\\centering\\scriptsize\\setlength{\\tabcolsep}{2.6pt}\n\\makebox[\\linewidth][c]{\\begin{tabular}{@{}lp{3.7cm}p{2.2cm}lrrrrrrrrrr@{}}\\toprule\n"
            "ID & Prefetcher & Family & Operator & Chain/step & Novelty & Cov. & Acc. & Model & IPC & Omn. & Stride & KiB & Page \\\\\\midrule\n"+'\n'.join(r)+
            f"\n\\bottomrule\\end{{tabular}}}}\n\\caption{{{esc(SHORT[m])} prefetchers; Model, IPC and Omn.\\ are changes over IP-stride (\\%).}}\\label{{tab:pfcatalog:{SLUG[m]}}}\\end{{table}}\n")
QH={'topk':'What does top-$k$ program search produce?','replay':'What does replay-based evolution produce?','got':'What does graph-of-thoughts search produce?',
    'v4':'What do the hybrid operators of V4 produce?','v3':'What does novelty-steered search (V3) produce?','v8':'What does the IPC-aware hybrid (V8) produce?'}
if __name__=='__main__':
    T=json.load(open(f'{B}/text.json')) if os.path.exists(f'{B}/text.json') else {}
    out=[PRE.replace('%%REPO%%',os.environ.get('PREFETCHREPO','https://github.com/OWNER/REPO/blob/main'))]
    out.append("\\clearpage\n\\section{Catalog of generated prefetchers}\\label{app:prefetcher-catalog}\n")
    out.append(T.get('intro','INTRO'))
    out.append("\\begin{table}[h]\\centering\\scriptsize\\setlength{\\tabcolsep}{3pt}\n\\makebox[\\linewidth][c]{\\begin{tabular}{@{}lrrrlp{3.0cm}rrrrrrrrr@{}}\\toprule\n"
               "Search & Proposals & Active & $n$ & Novelty & Most frequent families & Model & IPC ($n$) & Best & Omn. & Best & Stride & KiB & Dead & Errors \\\\\\midrule\n"+'\n'.join(overview())+
               "\n\\bottomrule\\end{tabular}}\n\\caption{Catalog by search; Model, IPC and Omn.\\ are median changes over IP-stride (\\%).}\\label{tab:pfcatalog-overview}\\end{table}\n")
    out.append(T.get('findings',''))
    for m in MO:
        x=[d for d in S if d['method']==m]
        if not x:
            out.append(f"\\subsection{{{QH[m]}}}\\label{{app:pfcatalog:{SLUG[m]}}}\n{T.get(m,'')}\n"); continue
        out.append(f"\\clearpage\\subsection{{{QH[m]} ({x[0]['id']} to {x[-1]['id']})}}\\label{{app:pfcatalog:{SLUG[m]}}}\n{T.get(m,'')}\n\n"+gtable(m,x))
        for d in x: out.append(card(d))
    os.makedirs(f'{B}/out',exist_ok=True)
    open(f'{B}/out/prefetcher_catalog.tex','w').write('\n\n'.join(out)+'\n')
    json.dump([{k:v for k,v in d.items() if k!='spec'} for d in S],open(f'{B}/out/catalog_index.json','w'),indent=1)
    print('cards with spec',sum(1 for d in S if d['spec']),'of',len(S),'; soplex ipc',sum(1 for d in S if d['ipc_so']),'omnetpp ipc',sum(1 for d in S if d['ipc_om']))
