import os,sys,json,csv,re,subprocess,concurrent.futures as cf,hashlib,time,datetime,threading
from pathlib import Path
D=Path(__file__).resolve().parent
history=Path(os.environ["MOSAIC_HISTORY_ROOT"]).resolve()
parent=history/"parent21"
prev29=history/"round29"
old=parent/"previous20/previous19/previous18/previous"
R=old/"base16/base15/base14/base13/base12/base11/base10/r09/recovered/recovered/recovered/recovered/recovered"
refs=["LRU","shippp","hawkeye","R29","R29best"]
spec=json.loads((D/"catalog.json").read_text())
catalog=list(spec)
lock=threading.Lock()
def stamp():return datetime.datetime.now(datetime.timezone.utc).isoformat()
def runid(job):return "r30-"+"-".join(map(str,job))
def jot(file,row):
 with lock:
  with (D/file).open("a") as f:f.write(json.dumps(row)+"\n")
sources={"training":{}, "screen":{}, "fresh":{}}
for row in csv.DictReader((D/"previous-workloads.csv").open()):
 if row["cohort"]=="training":
  sources["training"][row["workload"]]=old/row["archive_path"]
if (D/"acquisition.json").is_file():
 for record in json.loads((D/"acquisition.json").read_text()):
  if record["status"]!="verified":continue
  for stage,details in record["windows"].items():
   sources[stage][record["name"]]=D/"inputs"/details["filename"]
sources["parity"]={k:sources["training"][k] for k in ("mcf","canneal")}
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def path(job):
 w,p,a,seed=job;return D/'logs'/w/f'{p}_{a}_{seed}.log'
def compute(job):
 w,p,a,seed=job;src=sources[w][a];f=path(job);f.parent.mkdir(parents=True,exist_ok=True)
 warm,roi={"training":(200000,1400000),"screen":(200000,1000000),"fresh":(400000,2500000),"parity":(100000,600000)}[w]
 row=dict(run_id=runid(job),attempt=1,window=w,id=p,app=a,runtime_seed=seed,trace=src.name,started_utc=stamp(),model_calls=0,log_path=str(f.relative_to(D)))
 if not src.is_file():return dict(**row,status='missing_trace')
 if f.exists():return dict(**row,status='existing',sha256=sha(f))
 env=dict(os.environ)
 var=['GATE','PRICE','POLICY_LIB','PROGRAM_ID','ROUND_MODE','HORIZON','SAMPLE','TRIAL_MODE','TRIAL_SEED','LIFE_MODE','LIFE_WEIGHT','LIFE_SEED','EVIDENCE_MODE','EXPIRY_FILLS','ADJUSTMENT_CAP','VICTIM_MARGIN','INCUMBENT_EVIDENCE','FINAL_MARGIN','PAIR_ADMISSION','PAIR_PROBE','PAIR_UPDATE','PAIR_HORIZON','LATE_MODE','LATE_HORIZON','RACE_MODE','RACE_MARGIN','RACE_CARRY','RACE_DEADLINE','RACE_CHALLENGER','RACE_SLOTS','RACE_FOLLOW','RACE_POOL','WB_MODE','RACE_PASSIVE']
 for k in var:env.pop(k,None)
 if p=="old29LRU":exe=prev29/"bin/timedLRU"
 elif p in ["LRU","shippp","hawkeye"]:exe=R/"round06/repair-bin"/p
 elif p=="timedLRU":exe=D/"bin/timedLRU"
 else:
  exe=prev29/'bin/timed512' if p in ('old29','old29ghost','R29','R29best') else D/'bin/timed512'
  pid="11021123"
  lib=prev29/"bin/full.so" if p in ("R29","R29best","old29","old29ghost") else D/"bin/full.so"
  env.update(PRICE="40",HORIZON="1",SAMPLE="1",POLICY_LIB=str(lib),PROGRAM_ID=pid,ROUND_MODE="x",
             TRIAL_MODE="0",LIFE_MODE="3",LIFE_WEIGHT="16",LIFE_SEED=str(seed),EVIDENCE_MODE="0",
             EXPIRY_FILLS="0",ADJUSTMENT_CAP="0",VICTIM_MARGIN="0",INCUMBENT_EVIDENCE="0",
             FINAL_MARGIN="0",PAIR_ADMISSION="0",PAIR_PROBE="16",PAIR_UPDATE="1",PAIR_HORIZON="4",
             LATE_MODE="0",LATE_HORIZON="0")
  if p not in ("R29","old29"):
   mode,margin,horizon,slots,challenger,follow,pool,wb,life,passive=([0,0,16,1,1,0,0,14,0,0] if p=="R29best" else [0,0,16,1,1,0,0,14,3,0] if p=="old29ghost" else spec[p])
   env.update(WB_MODE=str(wb),LIFE_MODE=str(life),RACE_PASSIVE=str(passive))
   if mode:
    env.update(RACE_MODE=str(mode),RACE_MARGIN=str(margin),RACE_CARRY="1",
               RACE_DEADLINE=str(horizon),RACE_CHALLENGER=str(challenger),RACE_SLOTS=str(slots),RACE_FOLLOW=str(follow),RACE_POOL=str(pool))
 cmd=[str(exe),'-warmup_instructions',str(warm),'-simulation_instructions',str(roi),'-traces',src.name]
 row.update(cmd=cmd,cwd=str(src.parent),trace_sha256=sha(src),exe_sha256=sha(exe),env={k:env[k] for k in var if k in env})
 if 'POLICY_LIB'in env:row['policy_sha256']=sha(Path(env['POLICY_LIB']))
 jot('started.jsonl',dict(**row,status='started'));start=time.monotonic();tmp=f.with_suffix('.pending')
 try:
  with open(tmp,'wb') as fo:r=subprocess.run(cmd,cwd=src.parent,env=env,stdout=fo,stderr=subprocess.STDOUT,timeout=350)
  s=tmp.read_text(errors='replace');ok=r.returncode==0 and 'ChampSim completed all CPUs' in s and 'end of trace' not in s.lower()
  m=re.search(r'cumulative IPC:\s*([\d.]+) instructions:\s*(\d+) cycles:\s*(\d+)',s.split('Region of Interest Statistics',1)[-1])
  ok=bool(ok and m and roi<=int(m[2])<=roi+16)
  row.update(status='complete' if ok else 'failed',returncode=r.returncode,roi_target=roi,roi_count=int(m[2]) if m else None)
 except Exception as e:ok=False;row.update(status='failed',error=repr(e))
 dest=f if ok else f.with_suffix(f'.{time.time_ns()}.failed')
 if tmp.exists():tmp.rename(dest);row['sha256']=sha(dest)
 row.update(seconds=time.monotonic()-start,finished_utc=stamp(),log_path=str(dest.relative_to(D)));return row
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
 for k,v in re.findall(r'(\w+)=(-?\d+)', '\n'.join([x for x in full.splitlines() if x.startswith(('Round05 ','Round06 ','Round07 ','Round08 ','Round09 ','Round10 ','Round11 ','Round12 ','Round13 ','Round14 ','Round15 ','Round16 ','Round17 ','Round19 ','Round20 ','Round21 ','Round22 ','Round23 ','Round24 ','Round25 ','Round26 ','Round27 ','Round28 ','Round29 ','Round30 '))])):row['counter_'+k]=int(v)
 for kind in ['total','load','rfo','writeback','prefetch']:
  if kind+'_access' in row:assert row[kind+'_access']==row[kind+'_hit']+row[kind+'_miss']
 return row
def run(jobs,stage):
 (D/(stage+'-job-plan.json')).write_text(json.dumps(jobs,indent=2))
 with (D/(stage+'-jobs.jsonl')).open('a') as f,cf.ThreadPoolExecutor(int(os.environ.get("MOSAIC_WORKERS","8"))) as pool:
  fs={pool.submit(compute,j):j for j in jobs}
  for fu in cf.as_completed(fs):
   j=fs[fu]
   try:r=fu.result()
   except Exception as e:r=dict(run_id=runid(j),attempt=1,window=j[0],id=j[1],app=j[2],runtime_seed=j[3],status='failed',error=repr(e))
   f.write(json.dumps(r)+'\n');f.flush();print(r['window'],r['id'],r['app'],r['runtime_seed'],r['status'],flush=True)
 rows=[x for j in jobs if (x:=parse(j))]
 keys=list(dict.fromkeys(k for x in rows for k in x))
 with open(D/(stage+'-counters.csv'),'w') as f:
  wr=csv.DictWriter(f,fieldnames=keys);wr.writeheader();wr.writerows(rows)
if __name__=="__main__":
 stage=sys.argv[1]
 if stage not in ("training","screen","fresh","parity"):raise SystemExit("Specify training, screen or fresh")
 seeds={"training":(300011,300012),"screen":(300031,),"fresh":(300021,300022,300023),"parity":(300041,)}[stage]
 if stage=="fresh":
  assert (D/"selected.csv").exists(),"Nominate before diagnostic"
  assert sources["fresh"],"At least one verified confirmation window is required"
 policies={"screen":["runneraudit"],"parity":["old29LRU","timedLRU","old29","native","old29ghost","ghost_asym"]}.get(stage,refs+catalog)
 jobs=[(stage,policy,workload,seed) for workload in sources[stage] for seed in seeds for policy in policies]
 if not jobs:raise SystemExit(f"No verified inputs for {stage}")
 run(jobs,stage)
