import pathlib,hashlib,lzma,json,concurrent.futures,datetime,time
D=pathlib.Path(__file__).resolve().parent
def sha(p):
 with p.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def work(r):
 a=r['name'];src=pathlib.Path(r['local_dir'])/r['source']['key'];start=r['start'];dest=D/'inputs'/f'{a}-fresh.champsimtrace.xz'
 st=datetime.datetime.now(datetime.timezone.utc).isoformat();t=time.monotonic()
 r=dict(r)
 try:
  md5=hashlib.file_digest(src.open('rb'),'md5').hexdigest()
  assert 'md5:'+md5==r['source']['checksum'], (a,md5)
  r['source_sha256']=sha(src)
  raw=hashlib.sha256()
  with lzma.open(src) as inp,lzma.open(dest,'wb',preset=1) as out:
   inp.seek(start*64);left=3000000*64
   while left:
    b=inp.read(min(4*1024*1024,left))
    if not b:raise EOFError('short trace')
    raw.update(b);out.write(b);left-=len(b)
  r.update(status='verified',attempted_start=start,windows={'fresh':dict(start_record=start,stop_record=start+3000000,record_bytes=64,filename=dest.name,raw_sha256=raw.hexdigest(),sha256=sha(dest))})
 except Exception as e:r.update(status='failed',error=repr(e),windows={})
 r.update(run_id='r27-acquire-'+a,started_utc=st,finished_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),seconds=time.monotonic()-t)
 print(a,r['status'],flush=True);return r
if __name__=='__main__':
 with concurrent.futures.ThreadPoolExecutor(3) as pool:rs=list(pool.map(work,json.loads((D/'slice-plan.json').read_text())))
 (D/'acquisition.json').write_text(json.dumps(rs,indent=2))
