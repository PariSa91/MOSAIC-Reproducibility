"""Backfill archived original raw records without inferring missing historical metadata."""
import pathlib,json,hashlib,base64,gzip,re
D=pathlib.Path(__file__).resolve().parent
P=pathlib.Path('/workspace/scratch/d9fd72b56018/parent21')
safe=re.compile(rb'(?:-----BEGIN [A-Z ]*PRIVATE KEY-----)|(?:gh[pousr]_[A-Za-z0-9_]{20,})|(?:sk-[A-Za-z0-9_-]{25,})|(?:Authorization: Bearer [A-Za-z0-9._-]{10,})')
def sha(b):return hashlib.sha256(b).hexdigest()
def jl(rows):return ''.join(json.dumps(x,separators=(',',':'))+'\n' for x in rows)
for n,groups in [(20,[('final',P/'previous20/round20')]),(21,[('final',P/'round21'),('initial',P/'interrupted-attempt')])]:
 O=D.parent/f'r{n}-backfill';O.mkdir()
 manifest=[];stats={}
 for attempt,d in groups:
  allfiles={str(p.relative_to(d)):p for p in (d/'logs').rglob('*') if p.is_file()}
  used=set()
  for planfile in sorted(d.glob('*-job-plan.json')):
   stage=planfile.name.split('-job-plan')[0];plan=json.loads(planfile.read_text())
   ledger=d/(stage+'-jobs.jsonl');rows=[json.loads(x) for x in ledger.read_text().splitlines()] if ledger.exists() else []
   by={(r['window'],r['id'],r['app'],r['runtime_seed']):r for r in rows}
   assert len(by)==len(rows)
   assert set(by)<=set(tuple(x) for x in plan)
   batch=[]
   for job in plan:
    w,p,a,seed=job;rid=f'r{n}-{attempt}-{w}-{p}-{a}-{seed}';r=by.get(tuple(job));stem=f'logs/{w}/{p}_{a}_{seed}'
    paths=[k for k in allfiles if k.startswith(stem+'.')]
    assert len(paths)<=1,(rid,paths)
    path=paths[0] if paths else None
    raw=allfiles[path].read_bytes() if path else None
    if path:used.add(path)
    if raw is not None:assert not safe.search(raw),rid
    if r:assert raw is not None and sha(raw)==r['sha256'],rid
    status=r['status'] if r else ('historical_failed_unledgered' if path and path.endswith('.failed') else 'historical_unledgered_log' if path else 'planned_no_log')
    rec=dict(run_id=rid,attempt_name=attempt,planned_job=job,original_record=r,status=status,started_utc=None,finished_utc=None,timestamp_note='not recorded in original ledger',model_calls=0,raw_encoding='gzip+base64' if raw is not None else None,stdout_stderr_merged=True,raw_bytes=len(raw) if raw is not None else None,raw_sha256=sha(raw) if raw is not None else None,raw=base64.b64encode(gzip.compress(raw,mtime=0)).decode() if raw is not None else None)
    batch.append((rec,path))
    stats[status]=stats.get(status,0)+1
   for off in range(0,len(batch),20):
    name=f'{attempt}-{stage}-{off//20+1:02}.jsonl';part=batch[off:off+20]
    (O/name).write_text(jl([r for r,p in part]))
    for j,(r,p) in enumerate(part,1):manifest.append(dict(run_id=r['run_id'],status=r['status'],record_path=name,line=j,original_log_path=p,raw_sha256=r['raw_sha256'],raw_bytes=r['raw_bytes'],model_calls=0))
  assert used==set(allfiles),(n,attempt,set(allfiles)-used)
  if attempt=='initial':
   for name in ['run-initial-attempt.py','training-job-plan.json','training.log','continue.log']:
    b=(d/name).read_bytes();assert not safe.search(b);(O/('initial-'+name)).write_bytes(b)
 (O/'manifest.jsonl').write_text(jl(manifest))
 (O/'README.md').write_text(f'# Full Round {n} records recovered from private continuation\n\n{len(manifest)} planned invocations, including repeated and interrupted attempts, statuses {stats}. All preserved raw bytes encoded losslessly as gzip+base64. Original ledger SHA-256 checked wherever present. Unledgered logs have newly computed content hashes but no inferred exit status, command, duration, or timestamps. Raw files of zero bytes are retained as zero bytes. No historical model endpoint called. Original study contents remain unchanged.\n')
 (O/'SHA256SUMS').write_text(''.join(f'{sha(p.read_bytes())}  {p.name}\n' for p in sorted(O.iterdir())))
 print(n,len(manifest),stats)
