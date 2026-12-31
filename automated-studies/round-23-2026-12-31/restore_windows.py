"""Restore verified screen and confirmation windows by exact trace identity."""
import hashlib,json,lzma
from pathlib import Path
import sys

D=Path(__file__).resolve().parent
def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()

def restore(source_dir):
    root=D/"inputs"
    root.mkdir(exist_ok=True)
    for r in json.loads((D/"acquisition.json").read_text()):
        if r["status"]!="verified":
            continue
        original=source_dir/r["source"]["key"]
        if sha(original)!=r["source_sha256"]:
            raise ValueError(f"Unexpected source digest for {original.name}")
        with lzma.open(original) as uncompressed:
            for w in r["windows"].values():
                dest=root/w["filename"]
                if dest.exists():
                    if sha(dest)!=w["sha256"]:raise ValueError(f"Existing hash differs for {dest.name}")
                    continue
                uncompressed.seek(w["start_record"]*w["record_bytes"])
                remaining=(w["stop_record"]-w["start_record"])*w["record_bytes"]
                pending=dest.with_suffix(".pending")
                raw=hashlib.sha256()
                with lzma.open(pending,"wb",preset=1) as out:
                    while remaining:
                        b=uncompressed.read(min(remaining,4*1024*1024))
                        if not b:raise EOFError("short source")
                        raw.update(b)
                        out.write(b)
                        remaining-=len(b)
                if raw.hexdigest()!=w["raw_sha256"] or sha(pending)!=w["sha256"]:
                    raise ValueError(f"Window hash differs for {dest.name}")
                pending.rename(dest)

if __name__=="__main__":
    restore(Path(sys.argv[1]))
