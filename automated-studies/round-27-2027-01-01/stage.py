"""Losslessly package full simulation outputs and exact invocation records. No trace binaries."""
from pathlib import Path
import json,hashlib,gzip,base64,csv,re,shutil
D=Path(__file__).resolve().parent
O=D.parent/'public'
O.mkdir(exist_ok=False)
def sha(b):return hashlib.sha256(b).hexdigest()
def save(path,data):
 f=O/path;f.parent.mkdir(parents=True,exist_ok=True);f.write_bytes(data if isinstance(data,bytes) else data.encode())
def jsonl(rows):return ''.join(json.dumps(x,separators=(',',':'))+'\n' for x in rows)
def csvtext(rows):
 import io
 if not rows:return ''
 f=io.StringIO();w=csv.DictWriter(f,fieldnames=list(dict.fromkeys(k for x in rows for k in x)));w.writeheader();w.writerows(rows);return f.getvalue()
# Original source paths are execution-local paths (not a user's private directory); preserve exact bytes.
# Only explicit whitelist of research artifacts. No general environment dump.
assets=['PLAN.md','REVIEW.md','REPRODUCE.md','README.md','ATTEMPTS.md','REFERENCES.md','policy.cc','policy.diff','shim.cc','CHAMPSIM-LICENSE.txt','head-timing.diff','cache-timing.diff','build.sh','instrument.py','instrument_head.py','slice.py','restore_windows.py','run.py','search.py','report.py','stage.py','restore_logs.py','backfill.py','report.log','config.json','catalog.json','model-record.json','environment.txt','freeze.sha256','selection.sha256','parent-archive.sha256','source.sha256','binaries.sha256','previous-workloads.csv','acquisition.json','aggregate.csv','ablation.csv','selected.csv','selected-confirmation.csv','arm-aggregate.csv','proposals.csv','menus.json','mechanism-bank.json','ipc-and-labels.svg','similarity.svg','validation.log','auxiliary-invocations.jsonl','policy-build.log','acquisition.log','slice-plan.json','source-access.log','source-access.json','input-validation.log','verify_inputs.py','search.log']
for n in assets:save(n,(D/n).read_bytes())
for n in ['parity','training','fresh']:
 save(n+'-job-plan.json',(D/(n+'-job-plan.json')).read_bytes())
 save(n+'.log',(D/(n+'.log')).read_bytes())
 # keep entire parsed counters, split only at row boundaries
 rows=list(csv.DictReader((D/(n+'-counters.csv')).open()))
 for i in range(0,len(rows),20):save(f'counters/{n}-{i//20+1:02}.csv',csvtext(rows[i:i+20]))
rows=list(csv.DictReader((D/'per-run-margins.csv').open()))
for i in range(0,len(rows),35):save(f'counters/margins-{i//35+1:02}.csv',csvtext(rows[i:i+35]))
start=[json.loads(x) for x in (D/'started.jsonl').read_text().splitlines()]
starts={r['run_id']:r for r in start};assert len(starts)==len(start)
manifest=[];found=set()
for stage in ['parity','training','fresh']:
 planned=json.loads((D/(stage+'-job-plan.json')).read_text())
 jobs=[json.loads(x) for x in (D/(stage+'-jobs.jsonl')).read_text().splitlines()]
 assert len(planned)==len(jobs)
 assert {(a,b,c,d) for a,b,c,d in planned}=={(r['window'],r['id'],r['app'],r['runtime_seed']) for r in jobs}
 jobs=sorted(jobs,key=lambda x:x['run_id'])
 for off in range(0,len(jobs),15):
  batch=jobs[off:off+15];out=[]
  dest=f'full-logs/{stage}-{off//15+1:02}.jsonl'
  for i,r in enumerate(batch,1):
   rid=r['run_id'];assert rid in starts and rid not in found;found.add(rid)
   f=D/r['log_path'];raw=f.read_bytes();assert sha(raw)==r['sha256']
   assert not re.search(rb'(?:-----BEGIN [A-Z ]*PRIVATE KEY-----)|(?:gh[pousr]_[A-Za-z0-9_]{20,})|(?:sk-[A-Za-z0-9_-]{25,})|(?:Authorization: Bearer [A-Za-z0-9._-]{10,})',raw)
   record=dict(run_id=rid,started=starts[rid],finished=r,raw_encoding='gzip+base64',bytes=len(raw),sha256=sha(raw),stdout_stderr_merged=True,raw=base64.b64encode(gzip.compress(raw,mtime=0)).decode())
   assert gzip.decompress(base64.b64decode(record['raw']))==raw
   out.append(record)
   manifest.append(dict(run_id=rid,attempt=r['attempt'],status=r['status'],record_path=dest,line=i,original_log_path=r['log_path'],raw_sha256=sha(raw),raw_bytes=len(raw),model_calls=0))
  save(dest,jsonl(out))
assert len(found)==len(start)
save('run-manifest.jsonl',jsonl(manifest))
save('full-logs/README.md',f'# Complete raw simulation outputs\n\n{len(manifest)} individually identified simulator invocations; each JSONL record contains exact started and finished job records, original combined stdout/stderr compressed with gzip and encoded in base64, length, and original SHA-256. Run restore_logs.py to decode and verify. No log bytes redacted. See run-manifest.jsonl. Model calls: 0. Auxiliary build/acquisition records are in auxiliary-invocations.jsonl. Timestamp fields are in UTC.\n')
save('PUBLIC-PROVENANCE.md','# Public scope\n\nExact research source and plan; every simulator invocation, with complete lossless stdout/stderr, exact command, configuration, seed, hashes, timing and status; all counters, plots, search states and frozen selection. No private data, trace binaries, model weights, credentials, simulator binaries, or unlicensed external source. No model inference was called. The auxiliary invocation ledger distinguishes unavailable historical timestamps and interrupted attempts. Private nested archive preserves previous rounds, exact executable and trace windows.\n')
for f in O.rglob('*'):
 if f.is_file():
  b=f.read_bytes();assert not re.search(rb'(?:-----BEGIN [A-Z ]*PRIVATE KEY-----)|(?:gh[pousr]_[A-Za-z0-9_]{20,})|(?:sk-[A-Za-z0-9_-]{25,})|(?:Authorization: Bearer [A-Za-z0-9._-]{10,})',b),f
  b.decode()
save('SHA256SUMS',''.join(f'{sha(f.read_bytes())}  {f.relative_to(O)}\n' for f in sorted(O.rglob('*')) if f.is_file()))
