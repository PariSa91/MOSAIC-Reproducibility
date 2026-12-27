import os,subprocess,json,concurrent.futures as cf,time,hashlib
from pathlib import Path
D=Path(__file__).resolve().parent; R=D.parent/'replacement-r04'
inputs=json.loads((D/'inputs.json').read_text())
exe=R/'prefetch/sim512-prefetch'
assert json.loads((R/'prefetch-nomination.json').read_text())['selected']=='d4c1'
jobs=[(v,r) for v in ['NoPrefetch','NextLine','d4c1'] for r in inputs]
(D/'prefetch-jobs.json').write_text(json.dumps(jobs,indent=2))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(t):
 v,r=t;f=D/'traces'/r['file']; assert sha(f)==r['sha256']
 env=dict(os.environ,PF_DEGREE='0',PF_CONF='1',PF_NEXT='0')
 if v=='NextLine':env['PF_NEXT']='1'
 if v=='d4c1':env['PF_DEGREE']='4'
 p=D/'prefetch-logs'/(v+'_'+r['app']+'.log');p.parent.mkdir(exist_ok=True)
 cmd=[str(exe),'-warmup_instructions','100000','-simulation_instructions','850000','-traces',f.name]
 row=dict(id=v,app=r['app'],command=cmd,trace_sha256=r['sha256'],exe_sha256=sha(exe),mode={k:env[k] for k in ['PF_DEGREE','PF_CONF','PF_NEXT']})
 try:
  with p.open('wb') as w:x=subprocess.run(cmd,cwd=f.parent,env=env,stdout=w,stderr=subprocess.STDOUT,timeout=120)
  row.update(returncode=x.returncode,log_sha256=sha(p))
 except Exception as e:row.update(error=repr(e))
 return row
with (D/'prefetch-raw.jsonl').open('w') as w,cf.ThreadPoolExecutor(3) as pool:
 for r in pool.map(run,jobs):w.write(json.dumps(r)+'\n');w.flush();print(r['id'],r['app'],r.get('returncode'),flush=True)
