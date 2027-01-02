import csv,json,hashlib,sys
from pathlib import Path
import run
for r in csv.DictReader(open('previous-workloads.csv')):
 if r['cohort']=='training':
  p=run.sources['training'][r['workload']];assert run.sha(p)==r['sha256'];print(r['workload'],'verified')
for r in json.load(open('acquisition.json')):
 if r['status']!='verified':print(r['name'],'unavailable',r['error']);continue
 for w in r['windows'].values():
  assert run.sha(Path('inputs')/w['filename'])==w['sha256'];print(r['name'],'window',w['start_record'],w['stop_record'],'verified')
