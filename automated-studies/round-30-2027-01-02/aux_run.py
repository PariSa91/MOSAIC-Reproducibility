import sys,subprocess,datetime,time,json,hashlib,os
from pathlib import Path
D=Path(__file__).resolve().parent
rid=sys.argv[1];cmd=sys.argv[2:];log=D/'aux'/f'{rid}.log';assert not log.exists()
def stamp():return datetime.datetime.now(datetime.timezone.utc).isoformat()
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
row={'run_id':rid,'attempt':1,'cmd':cmd,'cwd':os.getcwd(),'started_utc':stamp(),'log_path':str(log.relative_to(D)), 'model_calls':0}
s=time.monotonic()
with (D/'auxiliary-started.jsonl').open('a') as f:f.write(json.dumps(row)+'\n')
with log.open('wb') as f:
 try:r=subprocess.run(cmd,stdout=f,stderr=subprocess.STDOUT);row.update(returncode=r.returncode,status='complete' if r.returncode==0 else 'failed')
 except Exception as e:row.update(status='failed',error=repr(e),returncode=127)
row.update(finished_utc=stamp(),seconds=time.monotonic()-s,sha256=sha(log),bytes=log.stat().st_size)
with (D/'auxiliary-invocations.jsonl').open('a') as f:f.write(json.dumps(row)+'\n')
print(rid,row['status'],row['seconds']);sys.exit(row['returncode'])
