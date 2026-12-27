from pathlib import Path
exec(Path('follow/stats.py').read_text().split("f=pd.read_csv('counters.csv')")[0].replace("'follow'","'isolate'"))
f=pd.read_csv('counters.csv');assert len(f)==32
st=f.set_index(['window','app','id'])
q=pd.read_csv('../follow/ratios.csv'); q=q[q.arm=='MOSAIC'].copy()
for key in ['LRU32','NoDuel32']:
 q['vs_'+key]=[r.ipc/st.loc[(r.window,r.app,'x00000010' if key=='LRU32' else r.id[:-1]+'1'),'ipc'] for r in q.itertuples()]
q['LRU32_vs_LRU']=q.vs_LRU/q.vs_LRU32
q.to_csv('ratios.csv',index=False)
for key,name in [(['window'],'summary'),(['window','app'],'by-workload'),(['window','seed'],'by-seed')]:
 b=q.groupby(key);t=b[['vs_LRU','vs_modified_control','vs_LRU32','vs_NoDuel32','LRU32_vs_LRU','vs_shippp','vs_hawkeye']].agg(lambda a:100*np.expm1(np.log(a).mean()))
 t.to_csv(name+'.csv');print(t.round(4).to_string())
