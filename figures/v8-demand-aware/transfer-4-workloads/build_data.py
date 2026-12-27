from pathlib import Path
import csv, re
p=Path(__file__).parent
s=(p/'source-reported-tables.md').read_text()
block=s.split('Four workloads, IPC change against LRU, 46 of 46 runs complete.')[1].split('- V5\'s own gain')[0]
rows=[]
names={'V5 chain 7 (leader)':'MOSAIC V8 chain 7','V5 chain 6':'MOSAIC V8 chain 6','V5 chain 8':'MOSAIC V8 chain 8','V5 lean (trade-off)':'MOSAIC V8 lean','AlphaEvolve-style chain 8 (leader)':'AlphaEvolve-style chain 8','AlphaEvolve-style chain 7':'AlphaEvolve-style chain 7','GoT chain 8 (leader)':'GoT chain 8','SHiP++ official':'SHiP++ (official)'}
workloads=['soplex','omnetpp','lbm','mcf']
for line in block.splitlines():
    if not line.startswith('| '): continue
    cells=[c.strip() for c in line.strip('|').split('|')]
    if cells[0] not in names: continue
    for w,cell in zip(workloads,cells[1:5]):
        for j,v in enumerate(cell.split('/')):
            modes=['none','LRU','SHiP++'] if cells[0].startswith('V5') else ['native']
            rows.append(dict(policy=names[cells[0]],fallback=modes[j],workload=w,trace={'soplex':'450.soplex-247B','omnetpp':'471.omnetpp-188B','lbm':'470.lbm-1274B','mcf':'429.mcf-217B'}[w],ipc_change_pct=float(v),source='report v12, four-workload table',search_workload='soplex' if cells[0].startswith('V5') or 'chain' in cells[0] else 'not applicable'))
# The official Hawkeye results are reported separately on the same CRC2 configuration.
for w,v in zip(workloads,[11.94,0.10,14.03,18.08]):
    rows.append(dict(policy='Hawkeye (official)',fallback='native',workload=w,trace=next(r['trace'] for r in rows if r['workload']==w),ipc_change_pct=v,source='report v12, official-source ten-workload table',search_workload='not applicable'))
for mode,v in [('none',-.08),('LRU',-.01)]:
    rows.append(dict(policy='MOSAIC V8 omnetpp chain 6',fallback=mode,workload='omnetpp',trace='471.omnetpp-188B',ipc_change_pct=v,source='report v12, omnetpp-only IPC check',search_workload='omnetpp'))
assert len([r for r in rows if r['policy'].startswith('MOSAIC')])==46
assert len(rows)==66
with (p/'ipc-transfer.csv').open('w') as f:
    wr=csv.DictWriter(f,fieldnames=rows[0].keys()); wr.writeheader(); wr.writerows(rows)
# Preserve new hardware comparison from the signature table.
with (p/'alphaevolve-chain7-hardware.csv').open('w') as f:
    f.write('policy,workload,ipc,ipc_change_pct,total_hit_pct,demand_hit_pct,novelty,model_calls,storage_KiB,transistors_million,power_mW,victim_ps,update_ps\nAlphaEvolve-style chain 7,soplex,0.3043,10.17,50.4,41.7,2.0,25,9.0,0.56,0.39,636,932\n')
