from pathlib import Path
import hashlib,json,subprocess
d=Path(__file__).resolve().parent/'repair-references'
for n,r in json.load(open(d/'sources.json')).items():
 p=d/n
 if not p.exists():subprocess.run(['curl','-fsSL','--max-time','60','-o',str(p),r['url']],check=True)
 assert hashlib.sha256(p.read_bytes()).hexdigest()==r['sha256'],n
 print(n,r['sha256'])
