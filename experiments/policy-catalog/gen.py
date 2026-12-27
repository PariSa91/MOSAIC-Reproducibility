#!/usr/bin/env python3
# Builds policy_catalog.tex from sel.json + spec/*.json (+ ipc csvs). One card per policy.
import json,os,re,statistics as st,collections,glob,csv
B='/home/user/workspace/repro/study/cat'
S=json.load(open(f'{B}/sel.json'))
MO=['FunSearch-style','AlphaEvolve-style','GoT','MOSAIC V3','Hybrid','MOSAIC V5']
SLUG={'FunSearch-style':'funsearch_style','AlphaEvolve-style':'alphaevolve_style','GoT':'got','Hybrid':'mosaic_v4','MOSAIC V3':'mosaic_v3','MOSAIC V5':'mosaic_v8'}
DISP={'FunSearch-style':'FunSearch-style','AlphaEvolve-style':'AlphaEvolve-style','GoT':'GoT','Hybrid':'MOSAIC V4 (hybrid)','MOSAIC V3':'MOSAIC V3','MOSAIC V5':'MOSAIC V8 (demand-aware)'}
SHORT={'FunSearch-style':'FunSearch-style','AlphaEvolve-style':'AlphaEvolve-style','GoT':'GoT','Hybrid':'MOSAIC V4','MOSAIC V3':'MOSAIC V3','MOSAIC V5':'MOSAIC V8'}
OPN={'topk':'top-$k$ edit','replay':'replay edit','start':'start','explore':'explore','exploit':'exploit','crossover':'crossover','Generate':'Generate','Refine':'Refine','Aggregate':'Aggregate'}
def repo_path(d):
    ch=re.search(r'_r(\d)_',d['chain']).group(1)
    return f"policies/{SLUG[d['method']]}/chain{ch}/{d['id']}_{os.path.basename(d['src'])}"
# ---- extra IPC from evaluator CSVs (cat_ipc_j*.csv), each normalised to the LRU of its own setup
def load_extra():
    ex={}
    for f in sorted(glob.glob(f'{B}/ipcres/*.csv')):
        rows=list(csv.DictReader(open(f,newline='')))
        lru=None
        for r in rows:
            if 'lru' in r['src'].lower() and (r.get('status') or 'ok')=='ok': lru=float(r['ipc'])
        for r in rows:
            m=re.search(r'(P\d{3})',r['src'])
            if not m: continue
            ok=(r.get('status') or 'ok').strip()=='ok'
            ex[m.group(1)]=dict(ok=ok,status=(r.get('status') or '').strip(),ipc=float(r['ipc']) if ok and r.get('ipc') else None,lru=lru or 0.276244,
                                pct=(float(str(r.get('ipc_vs_lru_pct','')).replace('%','').replace('+','')) if ok and r.get('ipc_vs_lru_pct') not in (None,'') else None))
    return ex
EX=load_extra()
# catalog order: baselines, then MOSAIC V3, V4, V8; ids are reassigned in that order (oid = id used in the work files)
ORDER=['FunSearch-style','AlphaEvolve-style','GoT','MOSAIC V3','Hybrid','MOSAIC V5']
for d in S: d['oid']=d['id']
S=[d for m in ORDER for d in S if d['method']==m]
for i,d in enumerate(S): d['id']=f"P{i+1:03d}"
NEW={d['oid']:d['id'] for d in S}
for d in S:
    d['repo_path']=repo_path(d)
    if d['ipc'] is not None and d.get('ipc_src') and 'f7/' in d['ipc_src']: d['ipc_pct']=round(100*(d['ipc']/0.276137-1),2)
    d['ipc_status']='measured' if d['ipc'] is not None else 'not measured'
    e=EX.get(d['oid'])
    if d['ipc'] is None and e:
        if e['ok']:
            d['ipc']=e['ipc']; d['ipc_pct']=round(100*(e['ipc']/e['lru']-1),2); d['ipc_status']='measured'
        else: d['ipc_status']='run failed: '+e['status'][:40]
    p=f"{B}/spec/{d['oid']}.json"
    d['spec']=json.load(open(p)) if os.path.exists(p) else None
def esc(s):
    s=str(s)
    s=s.replace('\\','/').replace('{','(').replace('}',')')
    for a,b in [('&','\\&'),('%','\\%'),('#','\\#'),('_','\\_'),('$','\\$'),('^','\\^{}'),('~','\\~{}')]: s=s.replace(a,b)
    s=s.replace('<->','$\\leftrightarrow$').replace('<-','$\\gets$').replace('->','$\\to$').replace('--','{-}{-}').replace('!=','$\\neq$')
    s=s.replace('<=','$\\leq$').replace('>=','$\\geq$').replace('<','$<$').replace('>','$>$').replace('|','$|$')
    s=s.replace('\u2013','--').replace('\u2014','--').replace('\u00d7','$\\times$')
    return s.encode('ascii','ignore').decode()
def sgn(x,n=1): return ('$+$' if x>=0 else '$-$')+f'{abs(x):.{n}f}'
KW=r'\b(if|then|else|for|do|return|and|or|not|in|while)\b'
def pline(l):
    ind=(len(l)-len(l.lstrip(' ')))//2; t=l.strip(); com=''
    if ' // ' in t: t,com=t.split(' // ',1)
    t=t.replace('\\','/').replace('{','(').replace('}',')')
    out=[]
    # tokenise operators before escaping
    rep=[('<-','\x01'),('!=','\x02'),('<=','\x03'),('>=','\x04'),('==','\x05'),('++','\x06'),('--','\x07'),('>>','\x08'),('<<','\x0e'),(' * ','\x0f')]
    for a,b in rep: t=t.replace(a,b)
    for a,b in [('&','\\&'),('%','\\%'),('#','\\#'),('_','\\_'),('$','\\$'),('^','\\^{}'),('~','\\~{}'),('<','$<$'),('>','$>$'),('|','$|$')]: t=t.replace(a,b)
    for a,b in [('\x01','$\\gets$'),('\x02','$\\neq$'),('\x03','$\\leq$'),('\x04','$\\geq$'),('\x05','$=$'),('\x06','{\\small$+\\!+$}'),('\x07','{\\small$-\\!-$}'),('\x08','$\\gg$'),('\x0e','$\\ll$'),('\x0f','\\,$\\cdot$\\,')]: t=t.replace(a,b)
    t=re.sub(KW,r'\\textbf{\1}',t)
    t=t.encode('ascii','ignore').decode()
    c=('\\quad{\\color{black!60}$\\triangleright$\\,'+esc(com)+'}') if com else ''
    return ind,t+c
def listing(spec):
    pc=spec['pseudocode']; n=[0]
    def block(head,lines):
        o=[]
        def ln(ind,t):
            n[0]+=1
            o.append(f"\\pcl{{{n[0]}}}{{{ind}}}{{{t}}}")
        ln(0,head)
        for l in lines:
            if not l.strip(): continue
            i,t=pline(l); ln(i+1,t)
        ln(0,'\\textbf{end procedure}')
        return '\n'.join(o)
    L=block('\\textbf{procedure} \\textsc{Victim}(\\textit{set})',pc['victim'])
    R=block('\\textbf{procedure} \\textsc{Update}(\\textit{set}, \\textit{way}, \\textit{type}, \\textit{hit})',pc['update'])
    stt=esc(pc.get('state') or '')
    return ("\\par\\smallskip\\noindent\\rule{\\linewidth}{0.6pt}\\par\\nointerlineskip\\vspace{2pt}\n"
            +(f"{{\\scriptsize\\noindent State: {stt}\\par}}\\vspace{{1pt}}\n" if stt else '')
            +"\\noindent\\begin{minipage}[t]{0.485\\linewidth}\\pcfont\n"+L+"\n\\end{minipage}\\hfill\\begin{minipage}[t]{0.485\\linewidth}\\pcfont\n"+R+"\n\\end{minipage}\n"
            +"\\par\\nointerlineskip\\vspace{3pt}\\noindent\\rule{\\linewidth}{0.6pt}\\par\n")
def wrapb(items,bold_event=True):
    o=[]
    for it in items:
        it=str(it)
        if bold_event and ':' in it:
            a,b=it.split(':',1); o.append('\\textbf{'+esc(a.strip())+':} '+esc(b.strip()))
        else: o.append(esc(it))
    return '\\\\ '.join(o)
W=13.6
def diagram(spec):
    ss=spec['structures'][:4]; n=len(ss); gap=0.3
    cw=min((W-(n-1)*gap)/n,5.6); tot=n*cw+(n-1)*gap; x0=(W-tot)/2
    xs=[x0+cw/2+i*(cw+gap) for i in range(n)]
    T=["\\begin{tikzpicture}[x=1cm,y=1cm]"]
    inp=', '.join(esc(i) for i in spec.get('inputs',[])) or 'none'
    T.append(f"\\node[cblk,minimum width={W}cm,text width={W-0.4}cm,align=center] (acc) at ({W/2},0) {{\\textbf{{LLC access}}\\quad inputs used: {inp}}};")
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
        live=bool(s.get('read_at_eviction',True)); nov=bool(s.get('novel'))
        sty='cst'+(',cnov' if nov else '')+('' if live else ',cdead')
        scope={'table':'global table','line':'per line','set':'per set','global':'global'}.get(s['kind'],s['kind'])
        name=f"\\textbf{{{esc(s['name'])}}} ({scope})"
        fields=' $\\cdot$ '.join(esc(f) for f in s.get('fields',[])) or '--'
        foot=esc(s.get('size') or '')+((' ; index: '+esc(s['index'])) if s.get('index') else '')
        if s['kind']=='table':
            body=(f"rectangle split,rectangle split parts=5,rectangle split part fill={{white,white,black!16,white,white}},rectangle split empty part height=1.1mm")
            txt=f"{name}\\nodepart{{two}}\\nodepart{{three}}{fields}\\nodepart{{four}}\\nodepart{{five}}{{\\cfoot {foot}}}"
        else:
            body=("rectangle split,rectangle split parts=3,rectangle split part fill={white,black!7,white}")
            txt=f"{name}\\nodepart{{two}}{fields}\\nodepart{{three}}{{\\cfoot {foot}}}"
        T.append(f"\\node[{sty},{body},anchor=north,text width={cw-0.35:.2f}cm,align=center] (s{i}) at ([yshift=-4.3mm]{x:.2f},0|-U.south) {{{txt}}};")
        if s.get('update'): T.append(f"\\draw[car{'' if live else ',cdeadar'}] (u{i}.south) -- (s{i}.north);")
        sn.append(f"(s{i})")
    T.append("\\node[fit="+''.join(sn)+",inner sep=0pt] (S) {};")
    steps='\\\\ '.join(f"{k+1}.~{esc(v)}" for k,v in enumerate(spec['victim'][:4]))
    T.append(f"\\node[cblk,anchor=north,text width={W-0.4}cm,align=left] (v) at ([yshift=-4.3mm]{W/2},0|-S.south) {{\\textbf{{Victim selection on a miss}}\\\\ {steps}}};")
    for i,s in enumerate(ss):
        if s.get('read_at_eviction',True): T.append(f"\\draw[car] (s{i}.south) -- (s{i}.south|-v.north);")
    T.append("\\node[cblk,anchor=north east] (vic) at ([yshift=-3.8mm]v.south east) {victim way};")
    T.append("\\draw[car] (vic.north|-v.south) -- (vic.north);")
    if spec.get('bypass'):
        T.append(f"\\node[cblk,cnov,anchor=north west,text width={W-3.2}cm,align=left] (byp) at ([yshift=-3.8mm]v.south west) {{\\textbf{{Bypass}} (access not inserted): {esc(spec['bypass'])}}};")
        T.append("\\draw[car] ([xshift=8mm]byp.north west|-v.south) -- ([xshift=8mm]byp.north west);")
    T.append("\\end{tikzpicture}")
    return '\n'.join(T)
CANON=[('SHiP++','SHiP++ (CRC 2017)'),('SHiP','SHiP (MICRO 2011)'),('DRRIP','DRRIP (ISCA 2010)'),('SRRIP','SRRIP (ISCA 2010)'),('DIP','DIP (ISCA 2007)'),('SDBP','SDBP (MICRO 2010)'),
       ('EAF','EAF (PACT 2012)'),('Evicted-address','EAF (PACT 2012)'),('PDP','PDP (MICRO 2012)'),('Protecting distance','PDP (MICRO 2012)'),('RLR','RLR (HPCA 2021)'),('Mockingjay','Mockingjay (HPCA 2022)'),('Hawkeye','Hawkeye (ISCA 2016)'),('LRU','LRU')]
def nearest(t):
    if not t: return '--'
    best=None
    for k,v in CANON:
        i=t.find(k)
        if i>=0 and (best is None or i<best[0]): best=(i,v)
    return best[1] if best else esc(t[:30])
ABL={'P015':"On the recorded soplex stream, removing the PC-gated bypass lowers the demand hit rate from 41.1\\% to 31.5\\%; the bypass carries the gain.",
     'P061':"On the recorded soplex stream, removing the transition-edge term leaves every victim unchanged; the gain comes from the one writeback bit per line, a rule close to CFLRU (CASES 2006).",
     'P085':"On the recorded soplex stream, with the audit learning switched off the policy makes the same decisions as LRU.",
     'P100':"On the recorded soplex stream, removing the class-preference term lowers the demand hit rate from 42.6\\% to 11.0\\%; a three-bit form without the pending and credit fields reaches $+$7.67\\% IPC at 12.0 KiB."}
def famname(f):
    f=f.strip()
    if f.startswith('other'):
        t=f.split(':',1)[1].strip() if ':' in f else 'other'
        return 'transition coverage' if ('transition' in t or 'coverage' in t) else t
    return f
def card(d):
    sp=d['spec']; o=[]
    title=esc(sp['title']) if sp else esc(d['gen_name'])
    ch=re.search(r'_r(\d)_',d['chain']).group(1)
    o.append("\\cardstart\\begin{lrbox}{\\cardbox}\\begin{minipage}{\\linewidth}")
    o.append(f"\\cardhead{{{d['id']}}}{{{title}}}")
    o.append(f"{{\\footnotesize\\noindent Search: {esc(DISP[d['method']])}, operator {OPN[d['operator']]}, chain {ch}, step {d['step']}. Name given by the model: {esc(d['gen_name'])}."+(f" Strategy family: {esc(famname(sp['family']))}." if sp else '')+"\\par}")
    near=nearest(d.get('nearest'))
    ipc=(sgn(d['ipc_pct'],2)+'\\%') if d['ipc_pct'] is not None and d['ipc_status']=='measured' else ('failed' if d['ipc_status'].startswith('run failed') else 'n.m.')
    bits=sp.get('storage_bits') if sp else None
    kib=(f"{bits/8192:.1f} KiB" if isinstance(bits,(int,float)) and bits else 'n.d.')
    o.append("\\par\\vspace{3pt}\\noindent{\\footnotesize\\setlength{\\tabcolsep}{3.1pt}\\begin{tabular}{@{}lllllll@{}}\\toprule\n"
             "Novelty & Nearest prior work & Total hit rate & Demand hit rate & Demand vs LRU & IPC vs LRU & State in code\\\\\\midrule\n"
             f"{d['nov']:.2f} & {near} & {d['hr']:.1f}\\% & {d['dhr']:.1f}\\% & {sgn(d['dgain'])} pts & {ipc} & {kib}\\\\\\bottomrule\\end{{tabular}}}}\\par")
    if sp:
        o.append("\\vspace{6pt}\\noindent\\centerline{"+diagram(sp)+"}")
    o.append("\\par\\vspace{5pt}")
    if sp:
        txt=esc(sp['summary'])
        if sp.get('novel_element'): txt+=' \\textbf{Element furthest from prior work:} '+esc(sp['novel_element'])
        notes=[esc(x) for x in (sp.get('inert') or [])]; bugs=[esc(x) for x in (sp.get('bugs') or [])]
        if notes: txt+=' \\textbf{State with no effect on the victim:} '+' '.join(x.rstrip('.')+'.' for x in notes[:3])
        if bugs: txt+=' \\textbf{Coding errors in the generated source:} '+' '.join(x.rstrip('.')+'.' for x in bugs[:3])
        if d['oid'] in ABL: txt+=' \\textbf{Measured ablation:} '+ABL[d['oid']]
        o.append("{\\small\\noindent "+txt+"\\par}")
        o.append(listing(sp))
    o.append(f"{{\\footnotesize\\noindent Source: \\href{{\\policyrepo/{d['repo_path']}}}{{\\nolinkurl{{{d['repo_path']}}}}}\\par}}")
    o.append(f"\\end{{minipage}}\\end{{lrbox}}\\cardput{{{d['id']}}}")
    return '\n'.join(o)
PRE=r"""% Catalog of generated policies. Built by gen.py from the per-policy cards; do not edit by hand.
% Requires: tikz (libraries arrows.meta, positioning, calc, fit, shapes.multipart), booktabs, xcolor, hyperref, amsmath, amssymb.
\providecommand{\policyrepo}{%%REPO%%}% base URL of the policy sources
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
\newcommand{\cfoot}{\fontsize{5.6}{6.4}\selectfont}
\newcommand{\pcfont}{\fontsize{7}{8.3}\selectfont}
\newcommand{\pcl}[3]{\noindent\raggedright\hangindent=\dimexpr 1.9em+#2\dimexpr 0.9em\relax\relax\hangafter=1\makebox[1.3em][r]{\fontsize{5.5}{6}\selectfont #1:}\hspace{0.6em}\hspace{#2\dimexpr 0.9em\relax}#3\par}
\newcommand{\cardstart}{\clearpage}
\newsavebox{\cardbox}
\newcommand{\cardput}[1]{\typeout{CARDHT #1 \the\dimexpr\ht\cardbox+\dp\cardbox\relax}\phantomsection\label{card:#1}\noindent\ifdim\dimexpr\ht\cardbox+\dp\cardbox\relax>0.965\textheight\makebox[\linewidth][c]{\resizebox*{!}{0.965\textheight}{\usebox{\cardbox}}}\else\usebox{\cardbox}\fi\par}
\newcommand{\cardhead}[2]{\noindent\rule{\linewidth}{1pt}\par\vspace{1pt}\noindent{\large\bfseries\sffamily #1\quad #2}\par\vspace{1pt}}
"""
def med(v): return st.median(v) if v else None
def fams(x,k=3):
    c=collections.Counter(famname(d['spec']['family']) for d in x if d['spec'])
    return ', '.join(f"{esc(a)} ({b})" for a,b in c.most_common(k))
def ipcs(x): return [d['ipc_pct'] for d in x if d['ipc_pct'] is not None and d['ipc_status']=='measured']
def kibs(x): return [d['spec']['storage_bits']/8192 for d in x if d['spec'] and isinstance(d['spec'].get('storage_bits'),(int,float)) and d['spec']['storage_bits']]
def overview():
    rows=[]
    for m in MO:
        first=True
        for op in ['topk','start','replay','explore','exploit','crossover','Generate','Refine','Aggregate']:
            x=[d for d in S if d['method']==m and d['operator']==op]
            if not x: continue
            ip=ipcs(x); kb=kibs(x)
            un=sum(1 for d in x if d['spec'] and (d['spec'].get('inert') or any(not s.get('read_at_eviction',True) for s in d['spec']['structures'])))
            bg=sum(1 for d in x if d['spec'] and d['spec'].get('bugs'))
            rows.append(('\\addlinespace ' if first and rows else '')+f"{esc(SHORT[m]) if first else ''} & {OPN[op]} & {len(x)} & {min(d['nov'] for d in x):.2f}--{max(d['nov'] for d in x):.2f} & "
                        +fams(x,2)+f" & {sgn(med([d['dgain'] for d in x]))} & "
                        +((sgn(med(ip),1)+f" ({len(ip)})") if ip else 'n.m.')+f" & {(f'{med(kb):.0f}' if kb else 'n.d.')} & {un} & {bg} \\\\")
            first=False
    return rows
def inp(x,name): return sum(1 for d in x if d['spec'] and any(name.lower()==i.lower() or name.lower() in i.lower() for i in d['spec']['inputs']))
def nk(x,kind): return sum(1 for d in x if d['spec'] and any(t.get('novel') and t['kind']==kind for t in d['spec']['structures']))
def fc(x,f): return sum(1 for d in x if d['spec'] and famname(d['spec']['family'])==f)
def facts(x):
    ip=ipcs(x); n=len(x)
    f=dict(n=n,nov=f"{st.mean(d['nov'] for d in x):.2f}",gmed=sgn(med([d['dgain'] for d in x])),gmin=sgn(min(d['dgain'] for d in x)),gmax=sgn(max(d['dgain'] for d in x)),
           pc=inp(x,'PC'),la=inp(x,'line address'),byp=sum(1 for d in x if d['spec'] and d['spec'].get('bypass')),
           bug=sum(1 for d in x if d['spec'] and d['spec'].get('bugs')),inert=sum(1 for d in x if d['spec'] and d['spec'].get('inert')),
           nt=nk(x,'table'),ng=nk(x,'global'),ns=nk(x,'set'),nl=nk(x,'line'),
           ipn=len(ip),ipmed=(sgn(med(ip),1)+'\\%') if ip else 'n.m.',ipmin=(sgn(min(ip),1)+'\\%') if ip else '',ipmax=(sgn(max(ip),1)+'\\%') if ip else '',
           best=max(x,key=lambda d:(d['ipc_pct'] if d['ipc_pct'] is not None and d['ipc_status']=='measured' else -99))['id'] if ip else '')
    return f
def ipcsum(base,mos):
    mb=[d for d in base+mos if d['ipc_pct'] is not None and d['ipc_status']=='measured']
    if len(mb)<len(base+mos): return ''
    SH={'FunSearch-style':'FunSearch-style','AlphaEvolve-style':'AlphaEvolve-style','GoT':'GoT','MOSAIC V3':'V3','Hybrid':'V4','MOSAIC V5':'V8'}
    tb=max(base+mos,key=lambda d:d['ipc_pct']); tm=max(mos,key=lambda d:d['ipc_pct'])
    nb=sum(1 for d in base if d['ipc_pct']<0); nm=sum(1 for d in mos if d['ipc_pct']<0)
    return (f" The highest IPC in the catalog is {tb['id']} from the {SH[tb['method']]} search ({sgn(tb['ipc_pct'],2)}\\% over LRU); the highest among the \\cfn{{}} variants is {tm['id']} from {SH[tm['method']]} ({sgn(tm['ipc_pct'],2)}\\%). "
            f"{nm} of the {len(mos)} \\cfn{{}} policies run slower than LRU, and {'none' if nb==0 else nb} of the {len(base)} baseline policies {'does' if nb<=1 else 'do'}.")
def ipcsent(f):
    if not f['ipn']: return "IPC was not measured for this group."
    return (f"Measured IPC on \\texttt{{soplex}} ranges from" if f['ipn']==f['n'] else f"Measured IPC on \\texttt{{soplex}} for {f['ipn']} of the {f['n']} ranges from")+f" {f['ipmin']} to {f['ipmax']} over LRU (median {f['ipmed']}; best {f['best']})."
def para(m):
    x=[d for d in S if d['method']==m]; f=facts(x); F=lambda k: fc(x,k)
    if m=='FunSearch-style':
        t=(f"The search keeps the $k$ best programs and asks the model to edit one of them. All {f['n']} selected policies stay inside the RRIP family: {F('set-dueling RRIP')} are set-dueling RRIP variants and {F('PC-indexed RRIP')} is PC-indexed. "
           f"{f['pc']} read the PC and none bypasses. In {f['ng']} policies the element the panel ranks furthest from prior work is the global duel selector, changed in what trains it or in which sets lead; the per-line state and the victim loop are the published ones. "
           f"Every policy scores {f['nov']} for novelty. Demand hit rate improves by {f['gmin']} to {f['gmax']} points over LRU (median {f['gmed']}).")
    elif m=='AlphaEvolve-style':
        t=(f"The search replays earlier programs with their scores and asks for an edit of the sampled parent. {F('PC-indexed RRIP')} of {f['n']} selected policies are PC-indexed RRIP and {F('set-dueling RRIP')} are set-dueling RRIP. "
           f"{f['byp']} policies refuse to insert some misses, a step no other search reaches in more than two selected policies, and in {f['nt']} the furthest element is a PC-indexed table that gates insertion or bypass. "
           f"Novelty is {f['nov']} for all. This group has the largest median demand gain, {f['gmed']} points (range {f['gmin']} to {f['gmax']}), and contains the policy with the highest demand hit rate of any search ({NEW['P015']}).")
    elif m=='GoT':
        t=(f"The search alternates exploring new thoughts with exploiting the best ones. {F('set-dueling RRIP')} of {f['n']} selected policies are set-dueling RRIP and {F('PC-indexed RRIP')} are PC-indexed RRIP; the remaining {f['n']-F('set-dueling RRIP')-F('PC-indexed RRIP')} leave the family "
           f"but score the same novelty, {f['nov']}. {f['pc']} read the PC and {f['byp']} bypass. The furthest element is spread across kinds of state (table {f['nt']}, global {f['ng']}, per line {f['nl']}, per set {f['ns']}), which matches a search with no pressure toward one direction. "
           f"Demand gain is {f['gmin']} to {f['gmax']} points (median {f['gmed']}).")
    elif m=='Hybrid':
        t=(f"V4 adds the Generate, Refine and Aggregate operators to the V3 objective. None of the {f['n']} selected policies is an RRIP variant: {f['la']} read the line address and {f['pc']} read the PC. "
           f"The strategies are {fams(x,6)}. The furthest element is a hashed table in {f['nt']} policies and per-set state in {f['ns']}. Mean novelty is {f['nov']}. "
           f"Demand gain spans {f['gmin']} to {f['gmax']} points (median {f['gmed']}); {f['bug']} of {f['n']} sources contain a coding error that changes behaviour.")
    elif m=='MOSAIC V3':
        t=(f"V3 scores a proposal on hit rate and on the panel's novelty rating and steers each edit away from mechanisms already tried. {f['ns']} of {f['n']} selected policies place their furthest element in per-set state: "
           f"small graphs or edge lists that relate the lines of one set ({F('line-relation graph')} policies), recency with a writeback bit ({F('recency + writeback')}), and transition-coverage rules ({F('transition coverage')}). {f['pc']} reads the PC and none bypasses. "
           f"Mean novelty is {f['nov']}, the highest of the six groups together with V8. The cost is hit rate: median demand gain is {f['gmed']} points (range {f['gmin']} to {f['gmax']}), and {f['bug']} of {f['n']} sources contain a coding error.")
    else:
        t=(f"V8 is the V4 hybrid with the objective and the fallback guard counting demand hits only. No selected policy reads the PC. {F('class preference')} of {f['n']} learn which class of line to evict from pairwise outcomes between classes, and "
           f"{F('evicted-line feedback')} learn from what happens to a line after it is evicted; the furthest element is a global table in {f['nt']} policies and a global register set in {f['ng']}. "
           f"Mean novelty is {f['nov']} and median demand gain is {f['gmed']} points (range {f['gmin']} to {f['gmax']}), so this is the only group that holds both. {f['inert']} of {f['n']} carry some state that cannot change a victim.")
    return t+' '+ipcsent(f)
def gtable(m,x):
    r=[]
    for d in x:
        ch=re.search(r'_r(\d)_',d['chain']).group(1)
        ipc=(sgn(d['ipc_pct'],2)) if d['ipc_pct'] is not None and d['ipc_status']=='measured' else ('failed' if d['ipc_status'].startswith('run failed') else 'n.m.')
        sp=d['spec']; kb=f"{sp['storage_bits']/8192:.1f}" if sp and sp.get('storage_bits') else 'n.d.'
        r.append(f"{d['id']} & {esc(sp['title']) if sp else esc(d['gen_name'])} & {OPN[d['operator']]} & {ch}/{d['step']} & {d['nov']:.2f} & {sgn(d['dgain'])} & {ipc} & {kb} & \\pageref{{card:{d['id']}}} \\\\")
    return ("\\begin{table}[h]\\centering\\scriptsize\\setlength{\\tabcolsep}{3.5pt}\n\\begin{tabular}{@{}lp{6.1cm}lrrrrrr@{}}\\toprule\n"
            "ID & Policy & Operator & Chain/step & Novelty & Gain & IPC & KiB & Page \\\\\\midrule\n"+'\n'.join(r)+
            f"\n\\bottomrule\\end{{tabular}}\n\\caption{{Policies from the {esc(SHORT[m])} search: novelty, demand hit-rate gain (points) and IPC change (\\%) over LRU on \\texttt{{soplex}}, and declared state.}}\\label{{tab:catalog:{SLUG[m]}}}\\end{{table}}\n")
QH={'FunSearch-style':'What does top-$k$ program search produce?','AlphaEvolve-style':'What does replay-based evolution produce?','GoT':'What does graph-of-thoughts search produce?',
    'Hybrid':'What do the hybrid operators of V4 produce?','MOSAIC V3':'What does novelty-steered search (V3) produce?','MOSAIC V5':'What does the demand-aware hybrid (V8) produce?'}
if __name__=='__main__':
    out=[PRE.replace('%%REPO%%',os.environ.get('POLICYREPO','https://github.com/OWNER/REPO/blob/main'))]
    nip=sum(1 for d in S if d['ipc_status']=='measured'); nfail=sum(1 for d in S if d['ipc_status'].startswith('run failed'))
    base=[d for d in S if d['method'] in MO[:3]]; mos=[d for d in S if d['method'] in MO[3:]]; assert min(d['nov'] for d in base)==max(d['nov'] for d in base)
    out.append("\\clearpage\n\\section{Catalog of generated policies}\\label{app:catalog}\n")
    out.append(f"""This appendix documents {len(S)} policies written by the six searches on \\texttt{{soplex}}, one page each. The policies were chosen by one rule fixed before the pages were written: within each search, proposals are ranked by the panel's novelty rating and then by demand hit-rate gain, and the top 14 are taken from each baseline search, 20 from V3, 18 from V4 and 20 from V8. One V8 policy ({NEW['P100']}, policy A of the anatomy section) is included by hand in place of the twentieth-ranked one. Policies are ordered by search, then by the operator that produced them, then by novelty.

Each page gives the policy's structure as a diagram, its pseudocode, a description written from the generated C++ source, and its measurements. In the diagram, an access updates each state structure through the rule in the thin box above it, and the structures feed the victim rule at the bottom; the structure drawn in blue holds the element the panel ranks furthest from prior work, and a dashed gray structure is written but cannot change any victim. Novelty is the mean rating of the frozen reviewer panel (1 to 5). Hit rates are measured on the \\texttt{{soplex}} LLC stream used by the search (LRU: 46.4\\% total, 25.1\\% demand). IPC is from ChampSim on \\texttt{{soplex}} with 20M warm-up and 80M measured instructions and is reported {('for all '+str(len(S))) if nip==len(S) else ('for '+str(nip)+' of the '+str(len(S)))} policies, each against the LRU run of the same simulator build{f'; {nfail} did not complete' if nfail else ''}. ``State in code'' counts the bits the source declares for the 2\\,MiB cache and is not a synthesized cost. The descriptions report the code as written, including state that has no effect and coding errors; where a name given by the model promises more than the code does, the description follows the code.

Table~\\ref{{tab:catalog-overview}} summarizes the catalog. The three baseline searches score novelty {max(d['nov'] for d in base):.2f} in every selected policy and stay with RRIP insertion, PC signatures and set dueling; what differs among them is which part they vary. The three \\cfn{{}} variants score {min(d['nov'] for d in mos):.2f} to {max(d['nov'] for d in mos):.2f} and replace those parts: V3 moves the new state into the set, V4 into hashed tables keyed by line address, and V8 into global tables that learn from demand outcomes.{ipcsum(base,mos)}
""")
    out.append("\\begin{table}[h]\\centering\\scriptsize\\setlength{\\tabcolsep}{3pt}\n\\begin{tabular}{@{}llrlp{4.3cm}rrrrr@{}}\\toprule\n"
               "Search & Operator & $n$ & Novelty & Most frequent strategies & Gain & IPC ($n$) & KiB & Unused & Errors \\\\\\midrule\n"+'\n'.join(overview())+
               "\n\\bottomrule\\end{tabular}\n\\caption{Catalog by search and operator: median demand hit-rate gain (points) and median IPC change (\\%) over LRU on \\texttt{soplex}, median declared state, and counts of policies with unused state and with coding errors.}\\label{tab:catalog-overview}\\end{table}\n")
    for m in MO:
        x=[d for d in S if d['method']==m]
        out.append(f"\\clearpage\\subsection{{{QH[m]} ({x[0]['id']} to {x[-1]['id']})}}\\label{{app:catalog:{SLUG[m]}}}\n{para(m)}\n\n"+gtable(m,x))
        for d in x: out.append(card(d))
    open(f'{B}/out/policy_catalog.tex','w').write('\n\n'.join(out)+'\n')
    json.dump([{k:v for k,v in d.items() if k!='spec'} for d in S],open(f'{B}/out/catalog_index.json','w'),indent=1)
    print('cards with spec',sum(1 for d in S if d['spec']),'of',len(S),'; ipc measured',nip,'failed',nfail)
