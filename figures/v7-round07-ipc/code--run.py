import os,sys,json,csv,re,subprocess,concurrent.futures as cf,hashlib,time
from pathlib import Path
D=Path(__file__).resolve().parent; R=D.parent
parents=['00000010','11021123']
codes=['0000','1000','2000','3100','4100','5100','6100','5111','5121','6121','7100','8100','8111','8121','8120']
catalog=[p+'_'+g for p in parents for g in codes]
groups={'training':(['mcf','facesim','Components'],None,200000,2200000),'W2_dev':(['lbm','milc'],R/'r02/round02/W2/traces',200000,2200000),'Athena_dev':(['ligra_CF','ligra_PageRankDelta'],R/'round04/extra/traces',100000,1100000),'NewLater':(['BFS','PageRankDelta','facesim'],D/'fresh',200000,2200000),'NewCanneal':(['canneal'],D/'fresh',200000,2200000)}
refs=['LRU','shippp','hawkeye','R5winner','R6clean','R6stream']
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def compute(job):
 w,p,a=job;apps,td,warm,roi=groups[w];out=D/'logs'/w;out.mkdir(parents=True,exist_ok=True);f=out/f'{p}_{a}.log'
 row=dict(window=w,id=p,app=a)
 if w=='training':td=R/'r02/round02/W2/traces' if a=='mcf' else R/'round06/fresh'
 sources=list(td.glob('*'+a+'*.xz'))
 if len(sources)!=1:return dict(**row,status='missing_trace',found=[str(s) for s in sources])
 src=sources[0]
 if f.exists():return dict(**row,status='existing',sha256=sha(f))
 env=dict(os.environ)
 for k in ['GATE','PRICE','POLICY_LIB','PROGRAM_ID','ROUND_MODE','HORIZON','SAMPLE']:env.pop(k,None)
 if p in ['LRU','shippp','hawkeye']:exe=R/'round06/repair-bin'/p
 elif p=='R5winner':
  exe=R/'round06/repair-bin/R5'
  env.update(GATE='300',POLICY_LIB=str(R/'round05/bin/full.so'),PROGRAM_ID='11021123',ROUND_MODE='x')
 elif p.startswith('R6'):
  exe=R/'round06/repair-bin/sim512'
  env.update(PRICE='20' if p=='R6clean' else '10',POLICY_LIB=str(R/'round06/bin/full.so'),PROGRAM_ID='11021123',ROUND_MODE='x')
 else:
  exe=R/'round06/repair-bin/sim512';pid,g=p.split('_');env.update(PRICE=g[:2],HORIZON=['1','8','32'][int(g[2])],SAMPLE=['1','4'][int(g[3])],POLICY_LIB=str(D/'bin/full.so'),PROGRAM_ID=pid,ROUND_MODE='x')
 cmd=[str(exe),'-warmup_instructions',str(warm),'-simulation_instructions',str(roi),'-traces',src.name]
 row.update(cmd=cmd,cwd=str(td),trace_sha256=sha(src),env={k:env[k] for k in ['GATE','PRICE','POLICY_LIB','PROGRAM_ID','ROUND_MODE','HORIZON','SAMPLE'] if k in env})
 start=time.monotonic();tmp=f.with_suffix('.pending')
 try:
  with open(tmp,'wb') as fo:r=subprocess.run(cmd,cwd=td,env=env,stdout=fo,stderr=subprocess.STDOUT,timeout=180)
  s=tmp.read_text(errors='replace');ok=r.returncode==0 and 'ChampSim completed all CPUs' in s and 'end of trace' not in s.lower()
  m=re.search(r'cumulative IPC:\s*([\d.]+) instructions:\s*(\d+) cycles:\s*(\d+)',s.split('Region of Interest Statistics',1)[-1])
  ok=bool(ok and m and roi<=int(m[2])<=roi+16)
  row.update(status='complete' if ok else 'failed',returncode=r.returncode,roi_target=roi,roi_count=int(m[2]) if m else None)
 except Exception as e:ok=False;row.update(status='failed',error=repr(e))
 dest=f if ok else f.with_suffix('.failed')
 if tmp.exists():tmp.rename(dest);row['sha256']=sha(dest)
 row['seconds']=time.monotonic()-start;return row
def parse(job):
 w,p,a=job;f=D/'logs'/w/f'{p}_{a}.log'
 if not f.exists():return None
 full=f.read_text();s=full.split('Region of Interest Statistics',1)[1];ip=re.search(r'cumulative IPC:\s*([\d.]+) instructions:\s*(\d+) cycles:\s*(\d+)',s)
 if not ip:return None
 row=dict(window=w,id=p,app=a,instructions=int(ip[2]),cycles=int(ip[3]),ipc=int(ip[2])/int(ip[3]),log_sha256=sha(f))
 for kind in ['TOTAL','LOAD','RFO','WRITEBACK']:
  q=re.search(r'LLC '+kind+r'\s+ACCESS:\s*(\d+)\s+HIT:\s*(\d+)\s+MISS:\s*(\d+)',s)
  if q:
   for key,val in zip(['access','hit','miss'],q.groups()):row[kind.lower()+'_'+key]=int(val)
 for field,regex in [('dram_read',r'RQ ROW_BUFFER_HIT:\s*(\d+)\s+ROW_BUFFER_MISS:\s*(\d+)'),('dram_write',r'WQ ROW_BUFFER_HIT:\s*(\d+)\s+ROW_BUFFER_MISS:\s*(\d+)'),('wq_full',r'WQ ROW_BUFFER_HIT:\s*\d+\s+ROW_BUFFER_MISS:\s*\d+\s+FULL:\s*(\d+)'),('dbus_congested',r'DBUS_CONGESTED:\s*(\d+)')]:
  m=re.search(regex,s);row[field]=sum(map(int,m.groups())) if m else None
 for k,v in re.findall(r'(\w+)=(-?\d+)', '\n'.join([x for x in full.splitlines() if x.startswith(('Round05 ','Gate ','Round06 ','Round07 '))])):row['counter_'+k]=int(v)
 return row
def run(jobs,stage):
 (D/(stage+'-job-plan.json')).write_text(json.dumps(jobs,indent=2))
 with (D/(stage+'-jobs.jsonl')).open('a') as f,cf.ThreadPoolExecutor(8) as pool:
  fs={pool.submit(compute,j):j for j in jobs}
  for fu in cf.as_completed(fs):
   j=fs[fu]
   try:r=fu.result()
   except Exception as e:r=dict(window=j[0],id=j[1],app=j[2],status='failed',error=repr(e))
   f.write(json.dumps(r)+'\n');f.flush();print(r['window'],r['id'],r['app'],r['status'],flush=True)
 rows=[x for j in jobs if (x:=parse(j))]
 keys=list(dict.fromkeys(k for x in rows for k in x))
 with open(D/(stage+'-counters.csv'),'w') as f:
  wr=csv.DictWriter(f,fieldnames=keys);wr.writeheader();wr.writerows(rows)
if __name__=='__main__':
 stage=sys.argv[1]
 if stage=='training':jobs=[('training',p,a) for p in refs+catalog for a in groups['training'][0]]
 else:
  pids=list(dict.fromkeys(r['id'] for r in csv.DictReader(open(D/'selected.csv'))))
  diag=catalog
  jobs=[(w,p,a) for w in ['W2_dev','Athena_dev','NewLater','NewCanneal'] for p in pids+refs+diag for a in groups[w][0]]
  jobs=list(dict.fromkeys(jobs))
 run(jobs,stage)
