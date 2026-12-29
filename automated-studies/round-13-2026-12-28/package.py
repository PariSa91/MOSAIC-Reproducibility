from run import *
import gzip,io,tarfile,zipfile,shutil
from itertools import chain

ROOT=D.parent
TAG='round-13-2026-12-28'
pub=ROOT/'publish'/TAG
pub.mkdir(parents=True,exist_ok=False)
input_rows=[]
for stage,group in sources.items():
    for app,file in group.items():
        input_rows.append(dict(window=stage,workload=app,filename=file.name,
              archived_path=str(file.relative_to(ROOT)),
              sha256=sha(file) if file.is_file() else '',
              status='verified-local' if file.is_file() else 'unavailable'))
with (D/'workloads.csv').open('w') as f:
    writer=csv.DictWriter(f,fieldnames=input_rows[0]);writer.writeheader();writer.writerows(input_rows)

def inventory(directory, name='SHA256SUMS'):
    paths=sorted(p for p in directory.rglob('*') if p.is_file() and p.name!=name)
    (directory/name).write_text(''.join(f'{sha(p)}  {p.relative_to(directory)}\n' for p in paths))
    return paths

# Public release uses an explicit extension allowlist and excludes all local trace and executable directories.
allowed={'.md','.py','.cc','.json','.jsonl','.csv','.log','.txt','.sha256','.pdf','.png'}
changed_records=[]
def sanitized(file):
    b=file.read_bytes()
    if file.suffix not in {'.png','.pdf'}:
        for prefix in (str(ROOT).encode(),b'<CONTINUATION_ROOT>'):
            b=b.replace(prefix,b'<CONTINUATION_ROOT>')
    original=file.read_bytes()
    if b!=original:
        changed_records.append((str(file.relative_to(D)),hashlib.sha256(original).hexdigest(),hashlib.sha256(b).hexdigest()))
    return b
for file in sorted(D.rglob('*')):
    if not file.is_file() or file.suffix not in allowed: continue
    rel=file.relative_to(D)
    if rel.parts[0] in {'logs','bin','fresh','__pycache__'}: continue
    dst=pub/rel;dst.parent.mkdir(parents=True,exist_ok=True);dst.write_bytes(sanitized(file))
with tarfile.open(pub/'logs.tar.gz','w:gz') as t:
    for file in sorted((D/'logs').rglob('*')):
        if not file.is_file(): continue
        rel=file.relative_to(D)
        b=sanitized(file)
        info=tarfile.TarInfo(str(rel));info.size=len(b);info.mode=0o644
        t.addfile(info,io.BytesIO(b))
for file in sorted(pub.rglob('*')):
    if file.is_file() and file.suffix not in {'.png','.pdf','.gz'}:
        s=file.read_text()
        assert not re.search(r'gh[pousr]_[A-Za-z0-9]{28,}|github_pat_[A-Za-z0-9_]{35,}|BEGIN (RSA |EC |OPENSSH )?PRIVATE KEY',s),file
with (pub/'original-text-hashes.csv').open('w') as out:
    w=csv.writer(out);w.writerow(['path','original_sha256','distributed_sha256']);w.writerows(changed_records)
inventory(pub)
dist=ROOT/'delivery';dist.mkdir(exist_ok=True)
pre=ROOT/'inputs'/'MOSAIC-Search-Round-12-2026-12-28.zip'
private_paths=[p for p in D.rglob('*') if p.is_file() and not (
    p.suffix in ('.pyc','.pending') or ('download' in p.relative_to(D).parts and p.suffix=='.xz'))]
private_paths=sorted(private_paths)
out=dist/'MOSAIC-Search-Round-13-2026-12-28.zip'
manifest=[(p,str(p.relative_to(ROOT))) for p in private_paths]+[(pre,'history/'+pre.name),(D/'prepare.sh','prepare.sh')]
with zipfile.ZipFile(out,'w',compression=zipfile.ZIP_DEFLATED,compresslevel=2) as z:
    z.writestr('SHA256SUMS',''.join(f'{sha(p)}  {name}\n' for p,name in manifest))
    for p,name in manifest:z.write(p,name)
with zipfile.ZipFile(out) as z:assert z.testzip() is None
print('Private archive',out,sha(out),out.stat().st_size)
print('Public files',len([p for p in pub.rglob('*') if p.is_file()]))
batch=ROOT/'upload-batches';batch.mkdir(exist_ok=False)
small=[];size=0;batches=[];binary=[];expected={}
for p in sorted(x for x in pub.rglob('*') if x.is_file()):
    b=p.read_bytes()
    path='automated-studies/'+TAG+'/'+str(p.relative_to(pub))
    sha1=hashlib.sha1(f'blob {len(b)}\0'.encode()+b).hexdigest()
    expected[path]=sha1
    if p.suffix in {'.png','.pdf','.gz'} or len(b)>120000:
        binary.append(dict(path=path,local=str(p),size=len(b),sha=sha1))
        continue
    if small and size+len(b)>115000:
        batches.append(small);small=[];size=0
    small.append(dict(path=path,type='blob',mode='100644',content=b.decode()))
    size+=len(b)
if small:batches.append(small)
for i,b in enumerate(batches):(batch/f'{i}.json').write_text(json.dumps(b))
(batch/'metadata.json').write_text(json.dumps(dict(batches=len(batches),binary=binary,expected=expected)))
