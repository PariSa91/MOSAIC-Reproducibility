# Lists the final source of every logged proposal (it < 1000, compiled) that has no panel score yet, in random order.
import json,glob,os,random
t=[]
for f in glob.glob("runs/*_r[0-2]/log.jsonl"):
    for l in open(f):
        d=json.loads(l)
        if int(d.get("it",0))>=1000 or not d.get("compiled") or not d.get("src"): continue
        s=d["src"]; s=s if os.path.exists(s) else os.path.join(os.path.dirname(f),"code",os.path.basename(s))
        if os.path.exists(s) and not os.path.exists(s[:-3]+".panel.json"): t.append(s)
random.shuffle(t); print("\n".join(t))
