"""Read back public raw logs to a new directory without modifying original artifacts."""
import json,hashlib,gzip,base64
from pathlib import Path
D=Path(__file__).resolve().parent
O=D/'recovered-logs'
O.mkdir(exist_ok=False)
for line in (D/'run-manifest.jsonl').read_text().splitlines():
 m=json.loads(line);r=json.loads((D/m['record_path']).read_text().splitlines()[m['line']-1])
 b=gzip.decompress(base64.b64decode(r['raw']))
 assert r['run_id']==m['run_id'] and len(b)==m['raw_bytes'] and hashlib.sha256(b).hexdigest()==m['raw_sha256']
 p=O/(m['run_id']+'.log');p.write_bytes(b)
print('Verified',len(list(O.glob('*.log'))),'raw logs')
