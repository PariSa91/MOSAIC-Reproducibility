import hashlib,json,lzma,subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
D=Path(__file__).resolve().parent
targets={"wrf":"481.wrf-1254B.",
         "libquantum":"462.libquantum-1343B.",
         "streamcluster":"parsec_2.1.streamcluster.simlarge.prebuilt.drop_250M.",
         "raytrace":"parsec_2.1.raytrace.simlarge.prebuilt.drop_23500M."}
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
        previous=D.parent/"round22/inputs"/entry["key"]
        if previous.is_file():
            original=previous
            out["retrieval"]="verified-copy"
        else:
            out["retrieval"]="zenodo"
            download(entry,original,name)
        if original.stat().st_size!=entry["size"] or digest(original,"md5")!=entry["checksum"].split(":")[1]:
            raise ValueError("source digest mismatch")
        out["source_sha256"]=digest(original,"sha256")
        windows={}
        bounds=(117_000_000,118_500_000,121_000_000,124_000_000) if name in ("streamcluster","raytrace") else (105_000_000,106_500_000,113_000_000,116_000_000)
        with lzma.open(original) as stream:
            for cohort,start,stop in (("screen",bounds[0],bounds[1]),("fresh",bounds[2],bounds[3])):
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

def download(entry,original,name):
        with (D/f"acquire-{name}.log").open("wb") as log:
            subprocess.run(["curl","-fL","--retry","1","--connect-timeout","12","--max-time","220",
                            "-o",original.name,entry["links"]["self"]],cwd=original.parent,
                           check=True,stdout=log,stderr=log)
if __name__=="__main__":
    with ThreadPoolExecutor(3) as pool:
        records=list(pool.map(acquire,list(targets.items())[:3]))
    if sum(r["status"]=="verified" for r in records)<2:
        records.append(acquire(("raytrace",targets["raytrace"])))
    (D/"acquisition.json").write_text(json.dumps(records,indent=2)+"\n")
    print([(r["name"],r["status"]) for r in records])
