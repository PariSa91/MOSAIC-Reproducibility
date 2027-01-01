import pathlib,hashlib,lzma,json,concurrent.futures,datetime
P=pathlib.Path('/tmp/mosaic-r25.315K0m/round25')
D=pathlib.Path(__file__).resolve().parent
source_dirs={'wrf':pathlib.Path('/tmp/mosaic-r24.eonVAr/round24/inputs'),'streamcluster':pathlib.Path('/workspace/scratch/d9fd72b56018/round22/inputs'),'bc':P/'inputs'}
starts={'wrf':170000000,'streamcluster':179000000,'bc':49000000}
def sha(p):
 with p.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def work(r):
 r=dict(r);a=r['name'];src=source_dirs[a]/r['source']['key'];start=starts[a]; dest=D/'inputs'/f'{a}-fresh.champsimtrace.xz'
 try:
  assert sha(src)==r['source_sha256']
  raw=hashlib.sha256()
  with lzma.open(src) as inp,lzma.open(dest,'wb',preset=1) as out:
   inp.seek(start*64);left=3000000*64
   while left:
    b=inp.read(min(4*1024*1024,left))
    if not b:raise EOFError('short source')
    raw.update(b);out.write(b);left-=len(b)
  r.update(status='verified',attempted_start=start,windows={'fresh':dict(start_record=start,stop_record=start+3000000,record_bytes=64,filename=dest.name,raw_sha256=raw.hexdigest(),sha256=sha(dest))})
 except Exception as e:r.update(status='failed',error=repr(e),windows={})
 print(a,r['status'],flush=True);return r
if __name__=='__main__':
 with concurrent.futures.ThreadPoolExecutor(3) as pool:rs=list(pool.map(work,json.loads((P/'acquisition.json').read_text())))
 (D/'acquisition.json').write_text(json.dumps(rs,indent=2))
