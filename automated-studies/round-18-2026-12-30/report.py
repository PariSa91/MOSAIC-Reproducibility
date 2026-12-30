"""Summarize native ChampSim matched ratios and audit/charge activation."""
from collections import Counter
import csv
import math
from statistics import geometric_mean
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from run import D, parents

def read(name):
    with (D/name).open() as f:
        return list(csv.DictReader(f))

def csvout(name,rows):
    if rows:
        with (D/name).open('w') as f:
            writer=csv.DictWriter(f,list(rows[0]));writer.writeheader();writer.writerows(rows)

def ipc(r):
    return int(r['instructions'])/int(r['cycles'])

def pct(n,d):
    return 100*(n/d-1)

def main():
    fresh=read('fresh-counters.csv')
    idx={(r['app'],int(r['runtime_seed']),r['id']):r for r in fresh}
    choices={(r['arm'],int(r['runtime_seed'])):r['id'] for r in read('selected.csv')}
    methods=['MOSAIC','Performance-only','Nearest','Uniform','R17','LRU','shippp','hawkeye']
    apps=['cf','fluidanimate']
    seeds=range(180021,180024)
    def choice(arm,seed):
        if arm=='R17':return 'R17-g64' if seed==180022 else 'R17-raw'
        return choices.get((arm,seed),arm)
    pairs=[]
    for arm in methods:
        for app in apps:
            for seed in seeds:
                k=choice(arm,seed)
                a=idx.get((app,seed,k))
                row=dict(arm=arm,app=app,seed=seed,id=k,ipc=ipc(a) if a else None)
                for ref in ('LRU','shippp','hawkeye','R17','Performance-only'):
                    b=idx.get((app,seed,choice(ref,seed)))
                    row[f'vs_{ref}_pct']=pct(ipc(a),ipc(b)) if a and b else None
                pairs.append(row)
    csvout('pairs.csv',pairs)
    agg=[]
    for app in ['all',*apps]:
        for arm in methods:
            rows=[r for r in pairs if r['arm']==arm and (app=='all' or r['app']==app)]
            out=dict(app=app,arm=arm,cases=sum(r['ipc'] is not None for r in rows),expected=len(rows))
            for k in [x for x in rows[0] if x.startswith('vs_')]:
                vs=[r[k] for r in rows if r[k] is not None]
                out[k]=(geometric_mean(1+x/100 for x in vs)-1)*100 if vs else None
            agg.append(out)
    csvout('aggregate.csv',agg)

    audit=[]
    for parent in parents:
        for h in (4,16,64):
            for app in apps:
                for seed in seeds:
                    ids=[parent+f'_{k}' for k in (f'a{h}',f'c{h}','h4')]
                    a,c,b=[idx.get((app,seed,k)) for k in ids]
                    row=dict(parent=parent,horizon=h,app=app,seed=seed)
                    for label,r in [('audit',a),('charge',c)]:
                        for col in ('discordGood','lateEligible','lateOpened','lateSuppressed','lateReturn',
                                    'lateNonDemand','lateExpired','lateLive','lateCharged','discordReject','lateBytes'):
                            row[f'{label}_{col}']=int(r['counter_'+col]) if r and r.get('counter_'+col) else None
                        if r:
                            assert row[f'{label}_lateEligible']==row[f'{label}_discordGood']
                    row['charge_vs_audit_pct']=pct(ipc(c),ipc(a)) if c and a else None
                    row['audit_vs_h4_pct']=pct(ipc(a),ipc(b)) if a and b else None
                    keys=('instructions','cycles','load_hit','rfo_hit','writeback_hit','dram_read','dram_write')
                    row['exact_counters']=all(a.get(k)==c.get(k) for k in keys) if a and c else None
                    audit.append(row)
    csvout('ablation.csv',audit)

    proposals=read('proposals.csv')
    fig,axes=plt.subplots(2,2,figsize=(8.8,5.8),sharex=True,sharey=True,layout='constrained')
    for ax,arm in zip(axes.flat,('MOSAIC','Performance-only','Nearest','Uniform')):
        ax.set_title(arm, loc='left',fontweight='bold',fontsize=10)
        chosen=[r for r in proposals if r['arm']==arm]
        for seed,color,mark in [('1801','#145670','o'),('1802','#965128','s'),('1803','#4d6471','^')]:
            group=[r for r in chosen if r['seed']==seed]
            x=[int(r['step']) for r in group]
            y=[float(r['similarity']) if r['status']=='measured' else math.nan for r in group]
            ax.plot(x,y,marker=mark,markersize=4,lw=1,color=color,alpha=.78,label=seed)
            missing=[xx for xx,yy in zip(x,y) if math.isnan(yy)]
            if missing: ax.scatter(missing,[.05]*len(missing),marker='x',label='Missing')
        ax.set_xticks(range(8));ax.set_ylim(0,1)
        ax.grid(alpha=.22)
    axes[0,0].legend(ncol=3,fontsize=7,loc='upper right',frameon=False)
    fig.supxlabel('Acquired proposal (0 = shared start)')
    fig.supylabel('Nearest published mechanism cosine')
    fig.savefig(D/'similarity.svg')
    plt.close(fig)
    fig,ax=plt.subplots(figsize=(7.3,3.4),layout='constrained')
    keys=['MOSAIC','Performance-only','Nearest','Uniform','R17','shippp','hawkeye']
    for k,w in enumerate(('all',*apps)):
        values=[next(a['vs_LRU_pct'] for a in agg if a['arm']==arm and a['app']==w) for arm in keys]
        ax.scatter([x+(k-1)*.18 for x in range(len(keys))],values,
                   marker=('D','o','s')[k],label=w,s=34)
    ax.set_xticks(range(len(keys)),keys,rotation=18,ha='right')
    ax.set_ylabel('IPC change vs. LRU (%)')
    ax.axhline(0,color='gray',lw=.7);ax.grid(axis='y',alpha=.23);ax.legend(frameon=False)
    fig.savefig(D/'ipc.svg')
    plt.close(fig)
    print('fresh=',len(fresh),'expected=',120,'ablation=',len(audit),
          'exact=',sum(r['exact_counters'] is True for r in audit))
    print('by arm:',[x for x in agg if x['app']=='all'])
    print('audit returns:',dict(Counter({f'{app}:{h}':sum(r['audit_lateReturn'] or 0 for r in audit if r['app']==app and r['horizon']==h) for app in apps for h in (4,16,64)})))

if __name__=='__main__':
    main()
