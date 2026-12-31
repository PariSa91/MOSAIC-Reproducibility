import hashlib, json, lzma, subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

D = Path(__file__).resolve().parent
OLD = D.parent.parent / "round17-restore"
meta = json.loads((D/"athena.json").read_text())
choices = dict(triangle="ligra_Triangle.com-lj.ungraph.gcc_6.3.0_O3.drop_750M",
               shortcut="ligra_Components-Shortcut.com-lj.ungraph.gcc_6.3.0_O3.drop_750M",
               cf="ligra_CF.com-lj.ungraph.gcc_6.3.0_O3.drop_154750M",
               fluidanimate="parsec_2.1.fluidanimate.simlarge.prebuilt.drop_9500M")

def digest(path, algorithm):
    with path.open("rb") as f:
        return hashlib.file_digest(f, algorithm).hexdigest()

def acquire(item):
    name, key = item
    entry, = (e for e in meta["files"] if e["key"].startswith(key+"."))
    local = OLD / "round17/download" / entry["key"]
    dst = D / "inputs" / f"{name}.champsimtrace.xz"
    result = dict(name=name, source=entry, start_record=(24_000_000 if name in ("triangle","shortcut") else 48_000_000),
                  stop_record=(27_000_000 if name in ("triangle","shortcut") else 51_000_000),
                  record_bytes=64, status="failed")
    try:
        if not local.is_file():
            local = D / "inputs" / entry["key"]
            with (D/f"acquire-{name}.log").open("ab") as log:
                subprocess.run(["curl","-fL","--retry","1","--connect-timeout","12","--max-time","85",
                                "-o",str(local),entry["links"]["self"]],check=True,stdout=log,stderr=log)
        if local.stat().st_size != entry["size"] or digest(local,"md5") != entry["checksum"].split(":")[1]:
            raise ValueError("source size or digest mismatch")
        result["source_sha256"] = digest(local,"sha256")
        remaining = (result["stop_record"]-result["start_record"])*64
        raw = hashlib.sha256()
        with lzma.open(local) as src, lzma.open(dst, "wb", preset=1) as out:
            src.seek(result["start_record"]*64)
            while remaining:
                chunk = src.read(min(4*1024*1024,remaining))
                if not chunk:
                    raise EOFError("short source")
                remaining -= len(chunk)
                raw.update(chunk)
                out.write(chunk)
        result.update(status="verified", raw_sha256=raw.hexdigest(), slice_sha256=digest(dst,"sha256"))
    except Exception as error:
        result["error"]=str(error).replace(str(D),".").replace(str(OLD),"prior")
    return result

if __name__ == "__main__":
    with ThreadPoolExecutor(4) as pool:
        rows = list(pool.map(acquire,choices.items()))
    (D/"acquisition.json").write_text(json.dumps(rows, indent=2)+"\n")
    print([(r["name"],r["status"]) for r in rows])
