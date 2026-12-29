"""Materialize only individually inspected UTF-8 files for public release."""
import csv
import hashlib
import json
import re
import shutil
from pathlib import Path

root = Path.cwd()
src = root / "publish" / "round-14-2026-12-29"
out = root / "publish-text" / src.name
batch = root / "upload-text-batches"
study = "automated-studies/" + src.name
out.mkdir(parents=True, exist_ok=False)
batch.mkdir(exist_ok=False)
allow = {".md",".py",".cc",".sh",".json",".jsonl",".csv",".log",".sha256",".txt"}
deny = re.compile(
    r"gh[pousr]_[A-Za-z0-9]{28,}|github_pat_[A-Za-z0-9_]{35,}|"
    r"BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY|"
    r"(?:Authorization: +Bearer|X-Amz-Signature=|AWS_SECRET_ACCESS_KEY=)|"
    r"/home/(?!example\b)|/workspace/scratch/|[A-Z0-9._%+-]+@(?:ncsu|gmail|outlook)\.",
    re.IGNORECASE,
)
redactions = []
def add(relative_path, original, content):
    assert relative_path.suffix in allow
    assert not deny.search(content), relative_path
    assert all(ch in ("\n", "\r", "\t") or ord(ch) >= 32 for ch in content), relative_path
    if content != original:
        redactions.append((str(relative_path),
            hashlib.sha256(original.encode()).hexdigest(),
            hashlib.sha256(content.encode()).hexdigest()))
    target = out / relative_path
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(content.encode("utf-8"))

for file in sorted(src.rglob("*")):
    if not file.is_file() or file.suffix not in allow or file.name in {"original-text-hashes.csv", "package.py"}:
        continue
    data = file.read_bytes().decode("utf-8")
    rendered = data.replace("[IPC plot](ipc.pdf)", "IPC plot (regenerate with analyze.py)")
    rendered = rendered.replace("[trajectories](trajectories.pdf)", "trajectories (regenerate with analyze.py)")
    rendered = rendered.replace("inside logs.tar.gz", "under logs/")
    rendered = rendered.replace("in logs.tar.gz", "under logs/")
    rendered = rendered.replace("extract `logs.tar.gz` inside a fresh copy", "use the individual simulator outputs under `logs/`")
    add(file.relative_to(src), data, rendered)

for file in sorted((root / "round14" / "logs").rglob("*")):
    if not file.is_file():
        continue
    assert file.suffix == ".log" and file.stat().st_size < 32_000, file
    relative = file.relative_to(root / "round14")
    data = file.read_bytes().decode("utf-8")
    add(relative, data, data.replace(str(root), "<CONTINUATION_ROOT>"))
shutil.copy2(__file__, out / "plaintext_release.py")
original = (src / "original-text-hashes.csv").read_text()
with (out / "original-text-hashes.csv").open("w") as f:
    f.write(original.rstrip("\n") + "\n")
    csv.writer(f).writerows(redactions)
paths = sorted(p for p in out.rglob("*") if p.is_file())
(out / "SHA256SUMS").write_text("".join(
    hashlib.sha256(p.read_bytes()).hexdigest() + "  " + str(p.relative_to(out)) + "\n"
    for p in paths
))
paths.append(out / "SHA256SUMS")
batches = []
large = []
small = []
size = 0
expected = {}
for p in paths:
    data = p.read_bytes()
    path = study + "/" + str(p.relative_to(out))
    sha = hashlib.sha1(f"blob {len(data)}\0".encode()+data).hexdigest()
    expected[path] = sha
    if len(data) > 110000:
        large.append(dict(path=path,local=str(p),size=len(data),sha=sha))
        continue
    if small and size + len(data) > 110000:
        batches.append(small)
        small = []
        size = 0
    small.append(dict(path=path,type="blob",mode="100644",content=data.decode()))
    size += len(data)
batches.append(small)
for i,b in enumerate(batches):
    (batch/f"{i}.json").write_text(json.dumps(b))
(batch/"metadata.json").write_text(json.dumps(dict(batches=len(batches),binary=[],large=large,expected=expected)))
print(f"{len(paths)} plain-text files in {len(batches)} tree batches with {len(large)} large UTF-8 entries")
