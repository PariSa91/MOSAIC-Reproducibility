import hashlib,json,lzma,subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
D=Path(__file__).resolve().parent
targets={"streamcluster":"parsec_2.1.streamcluster.simlarge.prebuilt.drop_250M.",
         "raytrace":"parsec_2.1.raytrace.simlarge.prebuilt.drop_23500M.",
         "wrf":"481.wrf-1254B.",
         "cf":"ligra_CF.com-lj.ungraph.gcc_6.3.0_O3.drop_154750M."}
meta=json.loads((D/"athena.json").read_text())["files"]
def digest(p,alg):
    with p.open("rb") as f:
        return hashlib.file_digest(f,alg).hexdigest()
def acquire(pair):
    name,key=pair
    entry,=(e for e in meta if e["key"].startswith(key))
    out=dict(name=name,source=entry,status="failed")
    original=D/"inputs"/entry["key"]
    try:
        with (D/f"acquire-{name}.log").open("wb") as log:
            subprocess.run(["curl","-fL","--retry","1","--connect-timeout","12","--max-time","220",
                            "-o",original.name,entry["links"]["self"]],cwd=original.parent,
                           check=True,stdout=log,stderr=log)
        if original.stat().st_size!=entry["size"] or digest(original,"md5")!=entry["checksum"].split(":")[1]:
            raise ValueError("source digest mismatch")
        out["source_sha256"]=digest(original,"sha256")
        windows={}
        with lzma.open(original) as stream:
            for cohort,start,stop in (("screen",104_000_000,105_500_000),("fresh",108_000_000,111_000_000)):
                dst=D/"inputs"/f"{name}-{cohort}.champsimtrace.xz"
                remaining=(stop-start)*64
                stream.seek(start*64)
                raw=hashlib.sha256()
                with lzma.open(dst,"wb",preset=1) as f:
                    while remaining:
                        b=stream.read(min(4*1024*1024,remaining))
                        if not b:raise EOFError("short source")
                        raw.update(b)
                        f.write(b)
                        remaining-=len(b)
                windows[cohort]=dict(start_record=start,stop_record=stop,record_bytes=64,filename=dst.name,
                                     raw_sha256=raw.hexdigest(),sha256=digest(dst,"sha256"))
        out.update(status="verified",windows=windows)
    except (OSError,ValueError,EOFError,subprocess.SubprocessError) as err:
        out["error"]=str(err).replace(str(D),".")
    return out
if __name__=="__main__":
    with ThreadPoolExecutor(3) as pool:
        records=list(pool.map(acquire,list(targets.items())[:3]))
    if sum(r["status"]=="verified" for r in records)<2:
        records.append(acquire(("cf",targets["cf"])))
    (D/"acquisition.json").write_text(json.dumps(records,indent=2)+"\n")
    print([(r["name"],r["status"]) for r in records])
