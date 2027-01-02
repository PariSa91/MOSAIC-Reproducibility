from pathlib import Path
import hashlib,json
D=Path(__file__).resolve().parent
out=[]
for r in json.loads((D/'acquisition.json').read_text()):
 if not r.get('run_id'):continue
 a=dict(r)
 a['raw_files']=[]
 for suf in ('log','headers'):
  p=D/'aux'/f"acquire-{r['name']}.{suf}"
  if p.exists():
   b=p.read_bytes();a['raw_files'].append(dict(path=str(p.relative_to(D)),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b)))
 out.append(a)
(D/'acquisition-manifest.jsonl').write_text(''.join(json.dumps(a)+'\n' for a in out))
