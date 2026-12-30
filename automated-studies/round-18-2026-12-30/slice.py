from pathlib import Path
import concurrent.futures, hashlib, json, lzma, sys
from run import D, old

def window(name):
    data=json.loads((old/'round17/download'/f'{name}.json').read_text())
    src=old/'round17/download'/data['filename']
    with src.open('rb') as f:
        assert hashlib.file_digest(f,'md5').hexdigest()==data['source']['checksum'].split(':')[1]
    assert src.stat().st_size==data['source']['size']
    with src.open('rb') as f:
        source_sha=hashlib.file_digest(f,'sha256').hexdigest()
    target=D/'fresh'/f'{name}.champsimtrace.xz'
    raw=hashlib.sha256()
    with lzma.open(src) as input_stream, lzma.open(target,'wb',preset=1) as output_stream:
        input_stream.seek(35_000_000*64)
        remaining=5_000_000*64
        while remaining:
            piece=input_stream.read(min(2**22,remaining))
            assert piece
            raw.update(piece)
            output_stream.write(piece)
            remaining-=len(piece)
    assert raw.hexdigest()!=data['raw_sha256']
    with target.open('rb') as f:
        slice_sha=hashlib.file_digest(f,'sha256').hexdigest()
    return dict(workload=name, source=data['source'], source_sha256=source_sha, start_record=35_000_000,
                stop_record=40_000_000, record_bytes=64, slice_raw_sha256=raw.hexdigest(),
                prior_raw_sha256=data['raw_sha256'], slice_xz_sha256=slice_sha)

if __name__=='__main__':
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        items=list(pool.map(window, ('cf','fluidanimate')))
    (D/'fresh-inputs.json').write_text(json.dumps(items,indent=2)+'\n')
