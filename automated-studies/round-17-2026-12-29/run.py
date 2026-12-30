import os,sys,json,csv,re,subprocess,concurrent.futures as cf,hashlib,time
from pathlib import Path
D=Path(__file__).resolve().parent
R=D.parent/'base16'/'base15'/'base14'/'base13'/'base12'/'base11'/'base10'/'r09'/'recovered'/'recovered'/'recovered'/'recovered'/'recovered'
parents=['00000010','11021123']
configs={
 'off':(0,0,0,0,0,0,0,16,1,4,0,0), 'raw':(3,16,0,0,0,0,0,16,1,4,0,0),
 'h4':(3,16,0,0,0,0,1,16,1,4,0,0),
 **{f'g{h}':(3,16,0,0,0,0,1,16,1,4,2,h) for h in (16,32,64)}}
codes=list(configs)
catalog=[p+'_'+g for p in parents for g in codes]
ablation={f'g{h}-audit':(3,16,0,0,0,0,1,16,1,4,1,h) for h in (16,32,64)}
refs=['LRU','shippp','hawkeye','R16']
keys={'cf':'ligra_CF.com-lj.ungraph.gcc_6.3.0_O3.drop_154750M.',
      'fluidanimate':'fluidanimate.simlarge.prebuilt.drop_9500M.'}
archive=json.loads((D/'athena.json').read_text())['files']
sources={
 'training':{
  'mcf':R/'r02/round02/W2/traces/429.mcf-22B.champsimtrace.xz',
  'canneal':R/'round07/fresh/parsec_2.1.canneal.simlarge.prebuilt.drop_5000M.length_15M.champsimtrace.xz',
  'cactu_s3477':D.parent/'base16'/'base15'/'base14'/'base13'/'base12'/'base11'/'base10'/'r09'/'round08/fresh/607.cactuBSSN_s-3477B.champsimtrace.xz'},
 'development':{
  'pagerank':D.parent/'base16'/'round16/fresh/ligra_PageRankDelta.com-lj.ungraph.gcc_6.3.0_O3.drop_56500M.length_208M.champsimtrace.xz',
  'raytrace':D.parent/'base16'/'round16/fresh/parsec_2.1.raytrace.simlarge.prebuilt.drop_23750M.length_250M.champsimtrace.xz'},
 'fresh':{a:D/'fresh'/next(x['key'] for x in archive if k in x['key']) for a,k in keys.items()}}
warm=200000;roi=2200000
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def path(job):
 w,p,a,seed=job;return D/'logs'/w/f'{p}_{a}_{seed}.log'
def compute(job):
 w,p,a,seed=job;src=sources[w][a];f=path(job);f.parent.mkdir(parents=True,exist_ok=True)
 warm,roi=(500000,4400000) if w!='training' else (200000,2200000)
 row=dict(window=w,id=p,app=a,runtime_seed=seed,trace=str(src.relative_to(D.parent)))
 if not src.is_file():return dict(**row,status='missing_trace')
 if f.exists():return dict(**row,status='existing',sha256=sha(f))
 env=dict(os.environ)
 var=['GATE','PRICE','POLICY_LIB','PROGRAM_ID','ROUND_MODE','HORIZON','SAMPLE','TRIAL_MODE','TRIAL_SEED','LIFE_MODE','LIFE_WEIGHT','LIFE_SEED','EVIDENCE_MODE','EXPIRY_FILLS','ADJUSTMENT_CAP','VICTIM_MARGIN','INCUMBENT_EVIDENCE','FINAL_MARGIN','PAIR_ADMISSION','PAIR_PROBE','PAIR_UPDATE','PAIR_HORIZON','LATE_MODE','LATE_HORIZON']
 for k in var:env.pop(k,None)
 if p in ['LRU','shippp','hawkeye']:exe=R/'round06/repair-bin'/p
 else:
  exe=R/'round06/repair-bin/sim512'
  if p=='R16':
   pid='11021123'
   mode,weight,evidence,margin,required,final,paired,probe,update,horizon,late,lateHorizon=configs['off']
   lib=D.parent/'base16/round16/bin/full.so'
  else:
   pid,g=p.split('_',1)
   mode,weight,evidence,margin,required,final,paired,probe,update,horizon,late,lateHorizon={**configs,**ablation}[g]
   lib=D/'bin/full.so'
  env.update(PRICE='40',HORIZON='1',SAMPLE='1',POLICY_LIB=str(lib),PROGRAM_ID=pid,ROUND_MODE='x',TRIAL_MODE='0',LIFE_MODE=str(mode),LIFE_WEIGHT=str(weight),LIFE_SEED=str(seed),EVIDENCE_MODE=str(evidence),EXPIRY_FILLS='0',ADJUSTMENT_CAP='0',VICTIM_MARGIN=str(margin),INCUMBENT_EVIDENCE=str(required),FINAL_MARGIN=str(final),PAIR_ADMISSION=str(paired),PAIR_PROBE=str(probe),PAIR_UPDATE=str(update),PAIR_HORIZON=str(horizon),LATE_MODE=str(late),LATE_HORIZON=str(lateHorizon))
 cmd=[str(exe),'-warmup_instructions',str(warm),'-simulation_instructions',str(roi),'-traces',src.name]
 row.update(cmd=cmd,cwd=str(src.parent),trace_sha256=sha(src),exe_sha256=sha(exe),env={k:env[k] for k in var if k in env})
 if 'POLICY_LIB'in env:row['policy_sha256']=sha(Path(env['POLICY_LIB']))
 start=time.monotonic();tmp=f.with_suffix('.pending')
 try:
  with open(tmp,'wb') as fo:r=subprocess.run(cmd,cwd=src.parent,env=env,stdout=fo,stderr=subprocess.STDOUT,timeout=350)
  s=tmp.read_text(errors='replace');ok=r.returncode==0 and 'ChampSim completed all CPUs' in s and 'end of trace' not in s.lower()
  m=re.search(r'cumulative IPC:\s*([\d.]+) instructions:\s*(\d+) cycles:\s*(\d+)',s.split('Region of Interest Statistics',1)[-1])
  ok=bool(ok and m and roi<=int(m[2])<=roi+16)
  row.update(status='complete' if ok else 'failed',returncode=r.returncode,roi_target=roi,roi_count=int(m[2]) if m else None)
 except Exception as e:ok=False;row.update(status='failed',error=repr(e))
 dest=f if ok else f.with_suffix('.failed')
 if tmp.exists():tmp.rename(dest);row['sha256']=sha(dest)
 row['seconds']=time.monotonic()-start;return row
def parse(job):
 w,p,a,seed=job;f=path(job)
 if not f.exists():return None
 full=f.read_text();s=full.split('Region of Interest Statistics',1)[1];ip=re.search(r'cumulative IPC:\s*([\d.]+) instructions:\s*(\d+) cycles:\s*(\d+)',s)
 if not ip:return None
 row=dict(window=w,id=p,app=a,runtime_seed=seed,instructions=int(ip[2]),cycles=int(ip[3]),ipc=int(ip[2])/int(ip[3]),log_sha256=sha(f))
 for kind in ['TOTAL','LOAD','RFO','WRITEBACK','PREFETCH']:
  q=re.search(r'LLC '+kind+r'\s+ACCESS:\s*(\d+)\s+HIT:\s*(\d+)\s+MISS:\s*(\d+)',s)
  if q:
   for key,val in zip(['access','hit','miss'],q.groups()):row[kind.lower()+'_'+key]=int(val)
 for field,regex in [('dram_read',r'RQ ROW_BUFFER_HIT:\s*(\d+)\s+ROW_BUFFER_MISS:\s*(\d+)'),('dram_write',r'WQ ROW_BUFFER_HIT:\s*(\d+)\s+ROW_BUFFER_MISS:\s*(\d+)'),('wq_full',r'WQ ROW_BUFFER_HIT:\s*\d+\s+ROW_BUFFER_MISS:\s*\d+\s+FULL:\s*(\d+)'),('dbus_congested',r'DBUS_CONGESTED:\s*(\d+)')]:
  m=re.search(regex,s);row[field]=sum(map(int,m.groups())) if m else None
 for k,v in re.findall(r'(\w+)=(-?\d+)', '\n'.join([x for x in full.splitlines() if x.startswith(('Round05 ','Round06 ','Round07 ','Round08 ','Round09 ','Round10 ','Round11 ','Round12 ','Round13 ','Round14 ','Round15 ','Round16 ','Round17 '))])):row['counter_'+k]=int(v)
 for kind in ['total','load','rfo','writeback','prefetch']:
  if kind+'_access' in row:assert row[kind+'_access']==row[kind+'_hit']+row[kind+'_miss']
 return row
def run(jobs,stage):
 (D/(stage+'-job-plan.json')).write_text(json.dumps(jobs,indent=2))
 with (D/(stage+'-jobs.jsonl')).open('a') as f,cf.ThreadPoolExecutor(8) as pool:
  fs={pool.submit(compute,j):j for j in jobs}
  for fu in cf.as_completed(fs):
   j=fs[fu]
   try:r=fu.result()
   except Exception as e:r=dict(window=j[0],id=j[1],app=j[2],runtime_seed=j[3],status='failed',error=repr(e))
   f.write(json.dumps(r)+'\n');f.flush();print(r['window'],r['id'],r['app'],r['runtime_seed'],r['status'],flush=True)
 rows=[x for j in jobs if (x:=parse(j))]
 keys=list(dict.fromkeys(k for x in rows for k in x))
 with open(D/(stage+'-counters.csv'),'w') as f:
  wr=csv.DictWriter(f,fieldnames=keys);wr.writeheader();wr.writerows(rows)
if __name__=='__main__':
 stage=sys.argv[1]
 if stage=='training':jobs=[('training',p,a,sd) for p in refs+catalog for a in sources['training'] for sd in (170011,170012)]
 else:
  jobs=[]
  for r in csv.DictReader(open(D/'selected.csv')):
   s=int(r['runtime_seed'])
   for w in ['fresh','development']:
    for a in sources[w]:
     jobs.append((w,r['id'],a,s))
     for p in refs:jobs.append((w,p,a,s))
  jobs=list(dict.fromkeys(jobs))
 run(jobs,stage)
