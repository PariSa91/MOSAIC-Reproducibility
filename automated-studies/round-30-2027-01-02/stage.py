"""Package exact logs and invocation records; public whitelist excludes trace binaries and executables."""
from pathlib import Path
import json,hashlib,gzip,base64,csv,re
D=Path(__file__).resolve().parent
O=D.parent/'public30'
O.mkdir(exist_ok=False)
def sha(b):return hashlib.sha256(b).hexdigest()
def save(path,data):
 f=O/path;f.parent.mkdir(parents=True,exist_ok=True);f.write_bytes(data if isinstance(data,bytes) else data.encode())
def jsonl(rows):return ''.join(json.dumps(x,separators=(',',':'))+'\n' for x in rows)
def csvtext(rows):
 import io
 if not rows:return ''
 f=io.StringIO();w=csv.DictWriter(f,fieldnames=list(dict.fromkeys(k for x in rows for k in x)));w.writeheader();w.writerows(rows);return f.getvalue()
safe=re.compile(rb'(?:-----BEGIN [A-Z ]*PRIVATE KEY-----)|(?:gh[pousr]_[A-Za-z0-9_]{20,})|(?:sk-[A-Za-z0-9_-]{25,})|(?:Authorization: Bearer [A-Za-z0-9._-]{10,})')
assets=['PLAN.md','REVIEW.md','REPRODUCE.md','README.md','ATTEMPTS.md','REFERENCES.md','policy.cc','policy.diff','shim.cc','CHAMPSIM-LICENSE.txt','head-timing.diff','cache-timing.diff','build.sh','instrument.py','instrument_head.py','run.py','search.py','report.py','paired.py','stage.py','restore_logs.py','backfill.py','backfill9-11.py','acquire30.py','acquisition_manifest.py','modify.py','aux_run.py','config.json','catalog.json','model-record.json','environment.txt','freeze.sha256','selection.sha256','parent-archive.sha256','source.sha256','binaries.sha256','previous-workloads.csv','acquisition.json','acquisition-manifest.jsonl','aggregate.csv','ablation.csv','partition-aggregate.csv','paired-search.csv','selected.csv','selected-confirmation.csv','arm-aggregate.csv','proposals.csv','menus.json','mechanism-bank.json','ipc-and-labels.svg','similarity.svg','validation.log','auxiliary-invocations.jsonl','auxiliary-started.jsonl','verify_inputs.py','prior-art-review.md','credit_diagnostic.py','credit-labels.csv','credit-contrasts.csv','credit-diagnostic.svg']
for n in assets:save(n,(D/n).read_bytes())
for n in ['parity','training','fresh']:
 save(n+'-job-plan.json',(D/(n+'-job-plan.json')).read_bytes())
 rows=list(csv.DictReader((D/(n+'-counters.csv')).open()))
 for i in range(0,len(rows),20):save(f'counters/{n}-{i//20+1:02}.csv',csvtext(rows[i:i+20]))
rows=list(csv.DictReader((D/'per-run-margins.csv').open()))
for i in range(0,len(rows),30):save(f'counters/margins-{i//30+1:02}.csv',csvtext(rows[i:i+30]))
start=[json.loads(x) for x in (D/'started.jsonl').read_text().splitlines()]
starts={r['run_id']:r for r in start};assert len(starts)==len(start)
manifest=[];found=set();logs=set()
for stage in ['parity','training','fresh']:
 planned=json.loads((D/(stage+'-job-plan.json')).read_text())
 jobs=[json.loads(x) for x in (D/(stage+'-jobs.jsonl')).read_text().splitlines()]
 assert len(planned)==len(jobs)
 assert {(a,b,c,d) for a,b,c,d in planned}=={(r['window'],r['id'],r['app'],r['runtime_seed']) for r in jobs}
 jobs=sorted(jobs,key=lambda x:x['run_id'])
 for off in range(0,len(jobs),12):
  batch=jobs[off:off+12];out=[]
  dest=f'full-logs/{stage}-{off//12+1:02}.jsonl'
  for i,r in enumerate(batch,1):
   rid=r['run_id'];assert rid not in found;found.add(rid);raw=None
   if r.get('log_path') and (D/r['log_path']).exists():
    f=D/r['log_path'];raw=f.read_bytes();logs.add(f);assert sha(raw)==r['sha256'];assert not safe.search(raw)
   assert r['status']!='complete' or (raw is not None and rid in starts)
   record=dict(run_id=rid,started=starts.get(rid),finished=r,raw_encoding='gzip+base64' if raw is not None else None,bytes=len(raw) if raw is not None else None,sha256=sha(raw) if raw is not None else None,stdout_stderr_merged=True,raw=base64.b64encode(gzip.compress(raw,mtime=0)).decode() if raw is not None else None)
   if raw is not None:assert gzip.decompress(base64.b64decode(record['raw']))==raw
   out.append(record)
   manifest.append(dict(run_id=rid,attempt=r['attempt'],status=r['status'],record_path=dest,line=i,original_log_path=r.get('log_path'),raw_sha256=record['sha256'],raw_bytes=record['bytes'],model_calls=0))
  save(dest,jsonl(out))
assert set(starts)<=found
assert logs=={p for p in (D/'logs').rglob('*') if p.is_file()}
save('run-manifest.jsonl',jsonl(manifest))
save('full-logs/README.md',f'# Complete raw simulation outputs\n\n{len(manifest)} individually identified simulator invocations; each JSONL record contains exact started and finished job records, original combined stdout/stderr compressed with gzip and encoded in base64, length, and original SHA-256. Run restore_logs.py to decode and verify. No log bytes redacted. See run-manifest.jsonl. Model calls: 0. Auxiliary build/acquisition records are in auxiliary-manifest.jsonl. Timestamp fields are UTC.\n')
a=[json.loads(x) for x in (D/'auxiliary-invocations.jsonl').read_text().splitlines()]
startaux=[json.loads(x) for x in (D/'auxiliary-started.jsonl').read_text().splitlines()]
assert {r['run_id'] for r in a}=={r['run_id'] for r in startaux}
am=[]; used=set()
for r in a:
 p=D/r['log_path'];b=p.read_bytes();assert sha(b)==r['sha256'];assert not safe.search(b);used.add(p)
 save(r['log_path'],b);am.append(dict(**r,record_path=r['log_path']))
# Acquisition requests have their individual timestamps, statuses and hashes. Preserve headers/logs.
for q in [json.loads(x) for x in (D/'acquisition-manifest.jsonl').read_text().splitlines()]:
 for r in q['raw_files']:
  p=D/r['path'];b=p.read_bytes();assert sha(b)==r['sha256'] and len(b)==r['bytes'];assert not safe.search(b);used.add(p);save(r['path'],b)
 am.append(dict(run_id=q['run_id'],attempt=1,cmd=q['cmd'],started_utc=q['started_utc'],finished_utc=q['finished_utc'],seconds=q['seconds'],status=q['status'],returncode=q.get('returncode'),raw_files=q['raw_files'],error=q.get('error'),model_calls=0))
assert used=={p for p in (D/'aux').iterdir() if p.is_file()}
save('auxiliary-manifest.jsonl',jsonl(am))
save('PUBLIC-PROVENANCE.md','# Public scope\n\nExact research source and frozen plan; every simulator invocation, complete lossless stdout/stderr, exact command/configuration, seed, hashes, duration/status and all parsed counters; auxiliary logs and missing metadata explicitly marked. No restricted trace binaries, model weights, credentials, personal data, simulator binaries or unlicensed external source. No external model inference was called. Prior archives and exact executable/trace bytes retained privately.\n')
for f in O.rglob('*'):
 if f.is_file():
  b=f.read_bytes();assert not safe.search(b),f;b.decode()
save('SHA256SUMS',''.join(f'{sha(f.read_bytes())}  {f.relative_to(O)}\n' for f in sorted(O.rglob('*')) if f.is_file()))
print('Simulations:',len(manifest),'auxiliary records:',len(am),'public paths:',len(list(O.rglob('*'))))
