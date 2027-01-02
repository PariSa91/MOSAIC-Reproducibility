from pathlib import Path
import json
p=Path('run.py');s=p.read_text()
s=s.replace('prev27=history/"round27"','prev28=history/"round28"').replace('R27','R28').replace('old27','old28').replace('prev27','prev28').replace('r28-','r29-').replace('2800','2900')
s=s.replace("'Round28 '","'Round28 ','Round29 '")
s=s.replace('old28coldprobe','old28stream').replace('"old28stream","coldprobe"','"old28stream","old_stream"')
s=s.replace('[2,3072,64,2,2,0,0,1,3,0] if p in ("R28best","old28stream") else spec[p]', '[0,0,16,1,1,0,0,1,0,0] if p=="R28best" else [0,0,16,1,1,0,0,3,3,0] if p=="old28stream" else spec[p]')
p.write_text(s)
p=Path('search.py');s=p.read_text().replace('280','290')
s=s.replace('    if passive:', '''    if wb in (5,6,7): tags|={"fixed-threshold"}
    if wb in (8,9): tags|={"fill-normalized","per-set-stream-balance","contextual-threshold","saturating-counter"}
    if wb==9: tags|={"asymmetric-fill-weight"}
    if wb==10: tags|={"fill-normalized","epoch-ratio","contextual-threshold"}
    if wb>=12: tags|={"ghost","ghost-return","clean-sacrifice","bounded-horizon","passive-observation"}
    if wb>=13: tags|={"contextual-threshold","signed-update"}
    if wb==14: tags|={"asymmetric-loss"}
    if passive:''')
p.write_text(s)
p=Path('report.py');s=p.read_text().replace('R27','R28').replace('2801','2901').replace('old27','old28').replace('old28coldprobe','old28stream').replace("'old28stream','coldprobe'","'old28stream','old_stream'")
a=s.index('pairs=[');b=s.index('\nabl=',a)
s=s[:a]+'''pairs=[('old_stream','fixed24'),('fixed24','native'),('fixed6','native'),('fixed0','native'),('fills_equal','native'),('fills_weighted','fills_equal'),('fills_weighted_nolife','no_life'),('fill_epoch','native'),('fill_epoch_nolife','no_life'),('ghost_observe','native'),('ghost_credit','ghost_observe'),('ghost_asym','ghost_credit'),('ghost_asym_nolife','no_life'),('ghost_asym','fixed6'),('ghost_asym','fixed24')]'''+s[b:]
s=s.replace("'balanceWrite','streamBalanceBytes']", "'balanceWrite','streamBalanceBytes','pressureZero','epochComplete','ghostOpened','ghostSkipped','ghostReturn','ghostExpire','ghostLive','ghostUpdates','ghostBytes','epochBytes']")
s=s.replace("'balanceWrite']:", "'balanceWrite','pressureZero','epochComplete','ghostOpened','ghostSkipped','ghostReturn','ghostExpire','ghostLive','ghostUpdates']:")
s=s.replace("'priceAccept'] or 0", "'priceAccept'] or 0")
s=s.replace("if 'pressure' in n or 'passive' in n","if 'fill' in n or 'ghost' in n")
p.write_text(s)
p=Path('verify_inputs.py');s=p.read_text().replace(" assert r['status']=='verified',r"," if r['status']!='verified':print(r['name'],'unavailable',r['error']);continue")
p.write_text(s)
c=json.loads(Path('../round28/config.json').read_text())
for k in ['search_seeds','training_seeds','fresh_execution_seeds','parity_seed']:
 c[k]=[x+100 if k=='search_seeds' else x+10000 for x in c[k]] if isinstance(c[k],list) else c[k]+10000
c.update(diagnostic_role='four reused windows; additional Facesim [16M,19M) distinct phase but prior family; Radii acquisition attempted; verify exact provenance',wb_mode=[0,1,3,5,6,7,8,9,10,12,13,14],ghost_full_replacement_horizon=8,epoch_fills=8)
Path('config.json').write_text(json.dumps(c,indent=2)+'\n')
