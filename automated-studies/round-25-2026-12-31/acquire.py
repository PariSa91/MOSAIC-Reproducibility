import hashlib
import json
import lzma
from pathlib import Path
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

D = Path(__file__).resolve().parent
prior, shared = map(Path, sys.argv[1:])
entries = json.loads((D/"athena.json").read_text())["files"]
specs = [
    ("wrf", "481.wrf-1254B.", 151_000_000, prior/"inputs"),
    ("streamcluster", "parsec_2.1.streamcluster.simlarge.prebuilt.drop_250M.", 157_000_000, shared/"round22/inputs"),
    ("bc", "ligra_BC.com-lj.ungraph.gcc_6.3.0_O3.drop_500M.", 31_000_000, None),
]
def hash_file(p, algorithm="sha256"):
    with p.open("rb") as stream:
        return hashlib.file_digest(stream, algorithm).hexdigest()

def acquire(spec):
    name, prefix, start, local = spec
    entry, = (e for e in entries if e["key"].startswith(prefix))
    record = dict(name=name, source=entry, status="failed", attempted_start=start)
    filename = entry["key"]
    original = local/filename if local is not None else D/"inputs"/filename
    try:
        if not original.is_file():
            original = D/"inputs"/filename
            with (D/f"acquire-{name}.log").open("wb") as log:
                subprocess.run(["curl","-fL","--retry","1","--connect-timeout","15",
                                "--max-time","100", "-o",filename,entry["links"]["self"]],
                               stdout=log, stderr=log, cwd=original.parent, check=True)
        if original.stat().st_size!=entry["size"] or hash_file(original, "md5")!=entry["checksum"].split(":")[1]:
            raise ValueError("Archive size or digest mismatch")
        record["source_sha256"]=hash_file(original)
        stop=start+3_000_000
        dst=D/"inputs"/f"{name}-fresh.champsimtrace.xz"
        raw=hashlib.sha256()
        with lzma.open(original) as src, lzma.open(dst,"wb",preset=1) as out:
            src.seek(start*64)
            todo=(stop-start)*64
            while todo:
                block=src.read(min(todo,4*1024*1024))
                if not block:
                    raise EOFError("Insufficient trace length")
                raw.update(block)
                out.write(block)
                todo-=len(block)
        record.update(status="verified",windows={"fresh":dict(start_record=start,stop_record=stop,
                      record_bytes=64,filename=dst.name,raw_sha256=raw.hexdigest(),sha256=hash_file(dst))})
    except (ValueError, OSError, EOFError, subprocess.SubprocessError) as exc:
        record["error"]=getattr(exc,"returncode",None) or str(exc)
    return record

with ThreadPoolExecutor(3) as pool:
    results=list(pool.map(acquire,specs))
if results[2]["status"]!="verified":
    cf=next(shared.glob("parent21/**/round17/fresh/ligra_CF*.xz")).parent
    results.append(acquire(("cf", "ligra_CF.com-lj.", 173_000_000, cf)))
(D/"acquisition.json").write_text(json.dumps(results,indent=2)+"\n")
print([(r["name"],r["status"]) for r in results])
