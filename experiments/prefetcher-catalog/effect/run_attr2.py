#!/usr/bin/env python3
# Stride-explained share of accepted requests and of first demand uses, per catalog entry and for the three references (model harness, search window).
import json,os,subprocess,sys
P='/home/user/workspace/repro/pf'; sys.path.insert(0,P); import pfeval
S=json.load(open(P+'/cat/sel.json')); out={}
HEAD='#include "pf_api.h"\nint pf_tagged(uint64_t,int,int);\n#define prefetch_line(a,l) pf_tagged((a),(l),__LINE__)\n#define pf_operate cand_operate\n#define pf_fill cand_fill\n#define pf_init cand_init\n#line 1\n'
J=[(d['id'],d['method'],d['src']) for d in S]+[('ref_ip_stride','ref','refs/ip_stride.cc'),('ref_next_line','ref','refs/next_line.cc')]
for i,m,s in J:
    w=f"/tmp/at2_{i}.cc"; exe=f"/tmp/at2_{i}"; o=f"/tmp/at2_{i}.txt"
    open(w,'w').write(HEAD+open(f"{P}/{s}").read())
    r=subprocess.run(['g++','-O2','-std=c++17','-w','-I',P+'/inc','-o',exe,w,P+'/attr/shim2.cc',P+'/harness_pf.cc'],capture_output=True,text=True)
    if r.returncode: out[i]={'error':r.stderr[:300]}; print(i,'BUILD FAIL'); continue
    subprocess.run([exe,pfeval.STREAM,str(pfeval.WARM),str(pfeval.MEAS),str(pfeval.NPH)],capture_output=True,env=dict(os.environ,ATTR_OUT=o),timeout=300)
    v={l.split()[0]:[int(x) for x in l.split()[1:]] for l in open(o)}
    a,u=v['ACC'],v['USE']; ta=sum(a) or 1; tu=sum(u) or 1
    out[i]=dict(acc=a,use=u,unowned=v['UNOWNED'][0],outside=v['OUTSIDE'][0],acc_stride=100*(a[1]+a[3])/ta,use_stride=100*(u[1]+u[3])/tu,use_conv=100*(u[1]+u[2]+u[3])/tu,uses=sum(u))
    print(i,m,'accepted %d stride-explained %.1f%% | first uses %d stride-explained %.1f%% stride-or-next-line %.1f%% | outside-load %d'%(sum(a),out[i]['acc_stride'],sum(u),out[i]['use_stride'],out[i]['use_conv'],v['OUTSIDE'][0]),flush=True)
    for f in (w,exe,o): os.remove(f)
json.dump(out,open(P+'/attr/stride_share.json','w'),indent=1)
