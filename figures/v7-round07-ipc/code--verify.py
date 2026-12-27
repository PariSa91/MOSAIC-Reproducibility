from pathlib import Path
import csv,json,re,hashlib,math,sys
D=Path(__file__).resolve().parent
def sha(p):
 h=hashlib.sha256();h.update(p.read_bytes());return h.hexdigest()
allrows=[]
for stage in ['training','test','confirmation']:
 j=D/(stage+'-jobs.jsonl')
 if not j.exists():continue
 rows=[json.loads(l) for l in j.read_text().splitlines()]
 expected=json.loads((D/(stage+'-job-plan.json')).read_text())
 assert len({tuple(x) for x in expected})==len(expected)
 keys={(x['window'],x['id'],x['app']):x for x in rows}
 tab={(r['window'],r['id'],r['app']):r for r in csv.DictReader(open(D/(stage+'-counters.csv')))}
 for w,p,a in expected:
  r=keys.get((w,p,a),{});status=r.get('status','missing');v=tab.get((w,p,a))
  rec=dict(stage=stage,window=w,id=p,app=a,status=status,log_hash=False,counts=False,ipc=False)
  if status=='complete':
   f=D/'logs'/w/f'{p}_{a}.log';txt=f.read_text();roi=txt[txt.index('Region of Interest Statistics'):]
   m=re.search(r'cumulative IPC:\s*[0-9.]+ instructions:\s*(\d+) cycles:\s*(\d+)',roi)
   assert v and m
   rec['log_hash']=sha(f)==r['sha256']==v['log_sha256']
   rec['counts']=int(m[1])==int(v['instructions']) and int(m[2])==int(v['cycles']) and int(m[1])>=r['roi_target'] and int(m[1])<=r['roi_target']+16 and r['returncode']==0 and 'ChampSim completed all CPUs' in txt
   rec['ipc']=math.isclose(int(m[1])/int(m[2]),float(v['ipc']),rel_tol=1e-14)
   for kind in ('TOTAL','LOAD','RFO','WRITEBACK'):
    match=re.search(r'LLC '+kind+r'\s+ACCESS:\s*(\d+)\s+HIT:\s*(\d+)\s+MISS:\s*(\d+)',roi)
    assert match
    assert int(match[1])==int(match[2])+int(match[3])
    assert all(int(match[i])==int(v[kind.lower()+'_'+field]) for i,field in zip([1,2,3],['access','hit','miss']))
  allrows.append(rec)
 assert len([r for r in rows if r['status']=='complete'])==len(tab)
with open(D/'verified-jobs.csv','w') as f:
 wr=csv.DictWriter(f,fieldnames=allrows[0].keys());wr.writeheader();wr.writerows(allrows)
bad=[r for r in allrows if r['status']=='complete' and not all(r[k] for k in ['log_hash','counts','ipc'])]
print("Expected:",len(allrows),"Complete:",sum(r['status']=='complete' for r in allrows),"Measurement mismatches:",len(bad))
assert not bad
