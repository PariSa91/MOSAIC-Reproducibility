from pathlib import Path
import json,subprocess,hashlib,lzma,concurrent.futures as cf
D=Path(__file__).resolve().parent
files=json.load(open(D/'athena.json'))['files']
keys={'radii':'ligra_Radii.com-lj.ungraph.gcc_6.3.0_O3.drop_750M.', 'shortcut':'ligra_Components-Shortcut.com-lj.ungraph.gcc_6.3.0_O3.drop_750M.', 'sphinx':'482.sphinx3-1522B.'}
def fetch(x):
 app,key=x; f=next(f for f in files if key in f['key']); tmp=D/'download'/f['key']; tmp.parent.mkdir(exist_ok=True); out=D/'fresh'/f['key']; out.parent.mkdir(exist_ok=True)
 offset=20000000
 info={'app':app,'source':f,'offset_instructions':offset,'length_instructions':5000000}
 try:
  with (D/'download'/f'{app}.log').open('wb') as o:
   p=subprocess.run(['curl','-fsSL','-C','-','--max-time','650',f['links']['self'],'-o',str(tmp)],stdout=o,stderr=o)
  if p.returncode:raise RuntimeError('curl '+str(p.returncode))
  if tmp.stat().st_size!=f['size']:raise ValueError('file size')
  with tmp.open('rb') as o: md5=hashlib.file_digest(o,'md5').hexdigest()
  assert 'md5:'+md5==f['checksum']
  with lzma.open(tmp) as a:
   a.seek(offset*64); data=a.read(5000000*64)
  assert len(data)==5000000*64
  out.write_bytes(lzma.compress(data,preset=1))
  info.update(status='complete',raw_sha256=hashlib.sha256(data).hexdigest(),trace_sha256=hashlib.sha256(out.read_bytes()).hexdigest(),filename=out.name)
 except Exception as e:info.update(status='failed',error=repr(e))
 (D/'download'/f'{app}.json').write_text(json.dumps(info,indent=2))
 print(app,info['status'],info.get('error',''),flush=True)
if __name__=='__main__':
 with cf.ThreadPoolExecutor(3) as pool:list(pool.map(fetch,keys.items()))
