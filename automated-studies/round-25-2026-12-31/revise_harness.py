from pathlib import Path

p=Path("run.py"); s=p.read_text().replace('prev23=history/"round23"','prev23=history/"round23"\nprev24=history/"round24"').replace('["LRU","shippp","hawkeye","R23"]','["LRU","shippp","hawkeye","R24"]')
s=s.replace('"isolated":10}', '"isolated":10,"head":11,"stricthead":12}').replace('("probe","block","cost","isolated")','("probe","block","cost","isolated","head","stricthead")')
s=s.replace('if p in ["LRU","shippp","hawkeye"]', 'if p=="old24LRU":exe=prev24/"bin/timedLRU"\n elif p in ["LRU","shippp","hawkeye"]')
s=s.replace("exe=R/'round06/repair-bin/sim512' if p=='old23' else D/'bin/timed512'", "exe=prev24/'bin/timed512' if p=='old24' else D/'bin/timed512'")
s=s.replace('lib=prev23/"bin/full.so" if p in ("R23","old23") else D/"bin/full.so"', 'lib=prev24/"bin/full.so" if p in ("R24","old24") else D/"bin/full.so"')
s=s.replace('("R23","old23","native")','("R24","old24","native")').replace('block|cost|service|isolated)', 'block|cost|service|isolated|head|stricthead)')
s=s.replace("'Round24 ')", "'Round24 ','Round25 ')").replace('["LRU","timedLRU","old23","R23"]', '["old24LRU","timedLRU","old24","native"]')
s=s.replace('  assert (D/"screening.csv").exists(),"Record screening before confirmation"\n','').replace("f.with_suffix('.failed')","f.with_suffix(f'.{time.time_ns()}.failed')")
s=s.replace('2400','2500')
p.write_text(s)
p=Path("search.py"); s=p.read_text().replace('240','250')
s=s.replace('return ("native","none",False)','return ("native","none",False,False)').replace('return (kind,mode,mode in ("block","cost","service","isolated"))',
'''return (kind,mode,mode in ("block","cost","service","isolated","head","stricthead"), mode=="stricthead")''')
s=s.replace('kind,mode,wide=attrs(candidate)', 'kind,mode,wide,strict=attrs(candidate)')
s=s.replace('"cost","service","isolated")', '"cost","service","isolated","head","stricthead")')
s=s.replace('if kind=="cold":', '''if mode in ("head","stricthead"):
        tags|={"rob-head","merged-load-membership","retirement-coincidence"}
    if strict:
        tags|={"single-remaining-memory-operand"}
    if kind=="cold":''')
p.write_text(s)
p=Path("report.py"); s=p.read_text().replace('240','250').replace('R23','R24').replace('Round 24','Round 25').replace('Round 23','Round 24')
s=s.replace('Measure LLC MSHR allocation-to-fill time and how much of that interval has exactly one LLC MSHR outstanding. The experimental controllers weight an eight-label vote block by service or isolated cycles. Exact IPC and counter parity against the preceding binaries is recorded separately. This timing captures LLC residence and overlapping slots. Retirement-critical delay remains unmeasured.',
'Weight eviction feedback by cycles when an unresolved load at the ROB head has an outstanding request through the LLC. Compare this signal with service time, miss counts, and equal votes in the inherited eight-label block. The strict version counts cycles only when the head has a single outstanding memory operation. These observations do not measure all causal retirement delay.')
s=s.replace('Screening uses independent windows of the same inputs and cannot change nominations or exclude results.', 'Previously observed families are fresh phases only. No confirmations inform nomination.')
p.write_text(s)
