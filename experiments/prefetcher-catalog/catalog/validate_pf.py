import json,sys,re
REQ=["id","title","family","summary","novel_element","inputs","structures","decision","throttle","degree","timing_aware","uses_fill","level_choice","pseudocode","storage_bits","storage_note","inert","bugs","confidence"]
FAM=["next-line/stream","PC stride","delta correlation","offset scoring","spatial footprint","temporal/address correlation","learned selector","hybrid/classifier","feedback control only"]
def chk(i):
    p=f'/home/user/workspace/repro/pf/cat/spec/{i}.json'; raw=open(p).read(); d=json.loads(raw); e=[]
    for k in REQ:
        if k not in d: e.append('missing '+k)
    if e: return e
    if d['id']!=i: e.append('id mismatch')
    if re.search(r'[^\x00-\x7f]',raw): e.append('non-ascii')
    flat=json.dumps(d)
    if '\\\\' in flat or '$' in flat: e.append('backslash or dollar in string')
    pc=d['pseudocode']
    if '{' in ''.join(str(v) for v in [d['title'],d['summary'],d['novel_element'],d['degree'],d['throttle'] or '']+d['decision']+pc['operate']+pc['fill']+d['inert']+d['bugs']): e.append('curly brace')
    if not (d['family'] in FAM or d['family'].startswith('other:')): e.append('bad family')
    if not 1<=len(d['structures'])<=4: e.append('structures count')
    if sum(1 for x in d['structures'] if x.get('novel'))>1: e.append('more than one novel')
    for x in d['structures']:
        for k in ["name","kind","size","index","fields","update","novel","read_at_decision"]:
            if k not in x: e.append('structure missing '+k)
        if x.get('kind') not in ('table','history','global'): e.append('bad kind')
        if len(x.get('fields',[]))>3 or len(x.get('update',[]))>3: e.append('too many fields/updates in '+x.get('name','?'))
    if not 1<=len(d['decision'])<=4: e.append('decision steps')
    if len(pc['operate'])>18 or len(pc['fill'])>8 or not pc['fill']: e.append('pseudocode length')
    for l in pc['operate']+pc['fill']:
        if len(l)>84: e.append('line too long: '+l[:30])
        if re.match(r'\s*end\b',l): e.append('end line present')
        if (len(l)-len(l.lstrip(' ')))%2: e.append('odd indent: '+l[:30])
    if len(d['summary'].split())>70: e.append('summary too long')
    for k in ("timing_aware","uses_fill","level_choice"):
        if not isinstance(d[k],bool): e.append(k+' not boolean')
    if d['confidence'] not in ('high','medium','low'): e.append('confidence')
    return e
for i in sys.argv[1:]:
    try: e=chk(i)
    except Exception as ex: e=[repr(ex)]
    print(i,'OK' if not e else 'FAIL: '+'; '.join(e))
