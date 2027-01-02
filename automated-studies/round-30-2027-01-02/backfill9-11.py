"""Recover historical raw bytes and exact original invocation ledgers. Never invent timestamps."""
from pathlib import Path
import hashlib, json, gzip,base64,re
D=Path(__file__).resolve().parent
P=D.parent/'history/history-root/parent21/previous20/previous19/previous18/previous'
safe=re.compile(rb'(?:-----BEGIN [A-Z ]*PRIVATE KEY-----)|(?:gh[pousr]_[A-Za-z0-9_]{20,})|(?:sk-[A-Za-z0-9_-]{25,})|(?:Authorization: Bearer [A-Za-z0-9._-]{10,})')
def sha(b):return hashlib.sha256(b).hexdigest()
def jl(rs):return ''.join(json.dumps(r,separators=(',',':'))+'\n' for r in rs)
for n,groups in [(9,[('main',P/'base16/base15/base14/base13/base12/base11/base10/r09/round09')]), (10,[('main',P/'base16/base15/base14/base13/base12/base11/base10/round10')]), (11,[('main',P/'base16/base15/base14/base13/base12/base11/round11')])]:
 O=D.parent/f'r{n}-backfill';O.mkdir()
 manifest=[];stats={};aux=[]
 for attempt,d in groups:
  allfiles={str(p.relative_to(d)):p for p in (d/'logs').rglob('*') if p.is_file()}
  used=set()
  for planfile in sorted(d.glob('*-job-plan.json')):
   stage=planfile.name.split('-job-plan')[0];plan=json.loads(planfile.read_text())
   ledger=d/(stage+'-jobs.jsonl');rows=[json.loads(x) for x in ledger.read_text().splitlines()] if ledger.exists() else []
   by={(r['window'],r['id'],r['app'],r['runtime_seed']):r for r in rows};assert len(by)==len(rows)
   assert set(by)<=set(tuple(x) for x in plan),(d,stage)
   batch=[]
   for job in plan:
    w,p,a,seed=job;rid=f'r{n}-{attempt}-{stage}-{w}-{p}-{a}-{seed}';r=by.get(tuple(job));stem=f'logs/{w}/{p}_{a}_{seed}'
    paths=[k for k in allfiles if k.startswith(stem+'.')];assert len(paths)<=1,(rid,paths)
    path=paths[0] if paths else None;raw=allfiles[path].read_bytes() if path else None
    if path:
     if path in used:assert r and r['status']=='existing',(rid,path,r)
     used.add(path)
    if raw is not None:assert not safe.search(raw),rid
    if r:assert raw is not None and sha(raw)==r['sha256'],rid
    status=r['status'] if r else ('historical_unledgered_log' if path else 'planned_no_log')
    rec=dict(run_id=rid,attempt_name=attempt,planned_job=job,original_record=r,status=status,started_utc=r.get('started_utc') if r else None,finished_utc=r.get('finished_utc') if r else None,timestamp_note='missing timestamps were not recorded in original ledger',model_calls=0,raw_encoding='gzip+base64' if raw is not None else None,stdout_stderr_merged=True,raw_bytes=len(raw) if raw is not None else None,raw_sha256=sha(raw) if raw is not None else None,raw=base64.b64encode(gzip.compress(raw,mtime=0)).decode() if raw is not None else None)
    batch.append((rec,path));stats[status]=stats.get(status,0)+1
   for off in range(0,len(batch),15):
    name=f'{attempt}-{stage}-{off//15+1:02}.jsonl';part=batch[off:off+15];(O/name).write_text(jl([r for r,p in part]))
    for j,(r,p) in enumerate(part,1):manifest.append(dict(run_id=r['run_id'],status=r['status'],record_path=name,line=j,original_log_path=p,raw_sha256=r['raw_sha256'],raw_bytes=r['raw_bytes'],model_calls=0))
  assert used==set(allfiles),(n,attempt,set(allfiles)-used)
  for p in sorted(d.glob('*.log')):
   b=p.read_bytes();assert not safe.search(b),p
   name=f'{attempt}-aux-{p.name}';(O/name).write_bytes(b)
   aux.append(dict(run_id=f'r{n}-{attempt}-historical-{p.stem}',record_path=name,original_log_path=p.name,raw_sha256=sha(b),raw_bytes=len(b),status='historical_auxiliary_log',started_utc=None,finished_utc=None,returncode=None,metadata_note='Original stdout/stderr or controller log; exact invocation boundary and timestamps not retained; no inferred exit status.',model_calls=0))
 (O/'manifest.jsonl').write_text(jl(manifest));(O/'auxiliary-manifest.jsonl').write_text(jl(aux))
 (O/'README.md').write_text(f'# Full Round {n} records recovered from private continuation\n\n{len(manifest)} planned simulator invocations; statuses {stats}, including distinct historical diagnostic or training-audit jobs. All raw bytes encoded losslessly as gzip+base64 and checked against original ledger hashes. {len(aux)} original auxiliary logs retained with missing historical metadata marked unavailable. No historical model endpoint called. Original study contents remain unchanged.\n')
 (O/'SHA256SUMS').write_text(''.join(f'{sha(p.read_bytes())}  {p.name}\n' for p in sorted(O.iterdir())))
 print(n,len(manifest),stats,len(aux))
