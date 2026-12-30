"""Recreate only the verified confirmation windows in the measured manifest."""
import argparse
import hashlib
import json
import lzma
from pathlib import Path

D=Path(__file__).resolve().parent

def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream,"sha256").hexdigest()

def restore(manifest, directory):
    for row in manifest:
        if row["status"]!="verified":
            continue
        original=directory/row["source"]["key"]
        if digest(original)!=row["source_sha256"]:
            raise ValueError(f"Unexpected source file: {original.name}")
        target=D/"inputs"/f"{row['name']}.champsimtrace.xz"
        target.parent.mkdir(exist_ok=True)
        if target.exists():
            if digest(target)!=row["slice_sha256"]:
                raise ValueError(f"Existing input has a different hash: {target.name}")
            continue
        temp=target.with_suffix(".pending")
        length=(row["stop_record"]-row["start_record"])*row["record_bytes"]
        raw=hashlib.sha256()
        with lzma.open(original) as src,lzma.open(temp,"wb",preset=1) as dst:
            src.seek(row["start_record"]*row["record_bytes"])
            while length:
                data=src.read(min(4*1024*1024,length))
                if not data:
                    raise EOFError("Short source file")
                length-=len(data)
                raw.update(data)
                dst.write(data)
        if raw.hexdigest()!=row["raw_sha256"] or digest(temp)!=row["slice_sha256"]:
            raise ValueError(f"Reconstructed window hash mismatch: {target.name}")
        temp.rename(target)

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("download_dir",type=Path)
    args=parser.parse_args()
    restore(json.loads((D/"acquisition.json").read_text()),args.download_dir)
