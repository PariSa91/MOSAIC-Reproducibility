import pathlib,json,hashlib,base64,gzip,re
D=pathlib.Path('/tmp/mosaic-r24.eonVAr/round24'); O=pathlib.Path(__file__).resolve().parent.parent/'r24-backfill'
def sha(b):return hashlib.sha256(b).hexdigest()
def out(p,data): (O/p).write_text(data)
def jl(rows):return ''.join(json.dumps(x,separators=(',',':'))+'\n' for x in rows)
manifest=[];found=set()
for stage in ['parity','screen','training','fresh']:
 rows=sorted([json.loads(x) for x in (D/(stage+'-jobs.jsonl')).read_text().splitlines()],key=lambda x:(x['id'],x['app'],x['runtime_seed']))
 plan=json.loads((D/(stage+'-job-plan.json')).read_text())
 assert {tuple(x) for x in plan}=={(r['window'],r['id'],r['app'],r['runtime_seed']) for r in rows}
 for off in range(0,len(rows),15):
  batch=[];dest=f'{stage}-{off//15+1:02}.jsonl'
  for i,r in enumerate(rows[off:off+15],1):
   rid='r24-'+ '-'.join(map(str,[r['window'],r['id'],r['app'],r['runtime_seed']]))
   p=D/'logs'/stage/f"{r['id']}_{r['app']}_{r['runtime_seed']}.log";b=p.read_bytes()
   assert sha(b)==r['sha256'] and p not in found
   assert not re.search(rb'(?:BEGIN .*PRIVATE KEY)|(?:gh[pousr]_[A-Za-z0-9_]{20,})|(?:sk-[A-Za-z0-9_-]{25,})|(?:Authorization: Bearer)',b)
   found.add(p)
   batch.append(dict(run_id=rid,original_record=r,started_utc=None,finished_utc=None,timestamps_note='not captured by the historical runner',model_calls=0,raw_encoding='gzip+base64',stdout_stderr_merged=True,bytes=len(b),sha256=sha(b),raw=base64.b64encode(gzip.compress(b,mtime=0)).decode()))
   manifest.append(dict(run_id=rid,status=r['status'],record_path=dest,line=i,original_log_path=str(p.relative_to(D)),raw_sha256=sha(b),raw_bytes=len(b),model_calls=0))
  out(dest,jl(batch))
assert found==set((D/'logs').rglob('*.log'))
out('manifest.jsonl',jl(manifest))
out('README.md',f'# Full Round 24 simulation log backfill\n\nAll {len(manifest)} original individual raw log files, matched against the original historical ledger SHA-256 values and matched job plans. Exact combined stdout/stderr retained losslessly as gzip+base64, with original run records, byte lengths, and hashes. No log bytes redacted. Stable IDs added at backfill. Original start/finish timestamps unavailable (elapsed seconds recorded). No LLM endpoint called by historical run. The original study files and manifest are unchanged.\n')
out('SHA256SUMS',''.join(f'{sha(p.read_bytes())}  {p.name}\n' for p in sorted(O.glob('*')) if p.is_file() and p.name!='SHA256SUMS'))
print('verified',len(manifest),'logs')
