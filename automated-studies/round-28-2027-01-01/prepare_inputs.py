import json, shutil, hashlib
from pathlib import Path
d=Path(__file__).resolve().parent
h=d.parent/'history'; out=[]
for p in [h/'round27',h/'parent26/round26']:
 for record in json.loads((p/'acquisition.json').read_text()):
  if p.name=='round26' and record['name']!='bc':continue
  w=record['windows']['fresh']; src=p/'inputs'/w['filename']; dest=d/'inputs'/w['filename']
  assert hashlib.sha256(src.read_bytes()).hexdigest()==w['sha256']
  shutil.copyfile(src,dest)
  record['prior_acquisition_status']=record['status'];record['status']='verified'
  record['role']='reused development diagnostic only'
  record['source_checkpoint']=p.name
  record.pop('local_dir',None)
  record.pop('run_id',None)
  for k in ['started_utc','finished_utc','seconds']:record.pop(k,None)
  record['windows']={'fresh':w};out.append(record)
(d/'acquisition.json').write_text(json.dumps(out,indent=2)+'\n')
