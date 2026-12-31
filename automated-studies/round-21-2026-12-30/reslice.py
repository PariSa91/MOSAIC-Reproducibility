import hashlib,json,lzma
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
D=Path(__file__).resolve().parent

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()

def extract(row):
    if row["name"] not in ("triangle","shortcut") or row["status"]!="verified":
        return row
    src=D/"inputs"/row["source"]["key"]
    assert digest(src)==row["source_sha256"]
    path=D/"inputs"/f"{row['name']}.champsimtrace.xz"
    pending=path.with_suffix(".pending")
    row.update(start_record=125_000_000,stop_record=128_000_000)
    raw=hashlib.sha256()
    remaining=(row["stop_record"]-row["start_record"])*64
    with lzma.open(src) as f,lzma.open(pending,"wb",preset=1) as out:
        f.seek(row["start_record"]*64)
        while remaining:
            data=f.read(min(4*1024*1024,remaining))
            if not data:
                raise EOFError("short input")
            remaining-=len(data)
            raw.update(data)
            out.write(data)
    pending.replace(path)
    row.update(raw_sha256=raw.hexdigest(),slice_sha256=digest(path))
    return row

if __name__=="__main__":
    archive=json.loads((D/"acquisition-pre-holdout.json").read_text())
    with ThreadPoolExecutor(2) as pool:
        rows=list(pool.map(extract,archive))
    (D/"acquisition.json").write_text(json.dumps(rows,indent=2)+"\n")
    print([(r["name"],r["start_record"],r["status"]) for r in rows])
