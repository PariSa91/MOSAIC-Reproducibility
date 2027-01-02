from pathlib import Path
import json,hashlib,lzma,shutil,subprocess,time,datetime
D=Path(__file__).resolve().parent;P=D.parent/'round29'
A=json.loads((D.parent/'history/parent26/parent25/round25/athena.json').read_text())['files']
def sha(p):
 with p.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def stamp():return datetime.datetime.now(datetime.timezone.utc).isoformat()
r=[]
for x in json.loads((P/'acquisition.json').read_text()):
 if x['status']!='verified' or x['name']=='facesim750':continue
 w=x['windows']['fresh'];p=P/'inputs'/w['filename'];assert sha(p)==w['sha256'];shutil.copyfile(p,D/'inputs'/w['filename'])
 # Prior run IDs not new acquisition
 for k in ('run_id','cmd','attempt','started_utc','finished_utc','seconds','returncode'):x.pop(k,None)
 x['role']='reused development diagnostic';x['source_checkpoint']='round29';r.append(x)
targets=[('facesim30','parsec_2.1.facesim.simlarge.prebuilt.drop_750M.length_250M.champsimtrace.xz',30000000),('components_shortcut','ligra_Components-Shortcut.com-lj.ungraph.gcc_6.3.0_O3.drop_750M.length_250M.champsimtrace.xz',12000000)]
for name,key,start in targets:
 source=next(x for x in A if x['key']==key);raw=P/'inputs'/key if name=='facesim30' else D/'inputs'/key;out=D/'inputs'/f'{name}-fresh.champsimtrace.xz'
 cmd=['curl','--fail','--location','--silent','--show-error','--max-time','90','--dump-header',str(D/'aux'/f'acquire-{name}.headers'),'-o',str(raw),source['links']['self']]
 a=dict(name=name,source=source,start=start);t=time.monotonic()
 if name!='facesim30':a.update(run_id='r30-acquire-'+name,attempt=1,cmd=cmd,started_utc=stamp(),model_calls=0)
 try:
  if name!='facesim30':
   with (D/'aux'/f'acquire-{name}.log').open('wb') as f:q=subprocess.run(cmd,stdout=f,stderr=subprocess.STDOUT)
   a['returncode']=q.returncode
   if q.returncode:raise ValueError('official source request failed; no bypass attempted')
  assert hashlib.file_digest(raw.open('rb'),'md5').hexdigest()==source['checksum'].split(':')[-1]
  a['source_sha256']=sha(raw);rh=hashlib.sha256()
  with lzma.open(raw) as inp,lzma.open(out,'wb',preset=1) as o:
   inp.seek(start*64);left=3000000*64
   while left:
    b=inp.read(min(left,4*1024*1024))
    if not b:raise EOFError('short trace')
    rh.update(b);o.write(b);left-=len(b)
  a.update(status='verified',role='additional phase; family novelty not claimed',windows={'fresh':dict(filename=out.name,start_record=start,stop_record=start+3000000,record_bytes=64,raw_sha256=rh.hexdigest(),sha256=sha(out))})
 except Exception as e:a.update(status='failed',error=repr(e),windows={})
 if a.get('run_id'):a.update(finished_utc=stamp(),seconds=time.monotonic()-t)
 r.append(a);print(name,a['status'],a.get('error'),flush=True)
(D/'acquisition.json').write_text(json.dumps(r,indent=2)+'\n')
