"""Builds loop_pf_v4.js from the frozen ../loop_v5.js (V8 loop; identical to loop_v4.js except the strings V5 changed) by listed exact
substitutions. Every substitution must match exactly once (asserted). METHOD ("v4" or "v8") is set in the cell; v4 and v8 differ only in
the KEEP and idea-instruction objective words, mirroring loop_v4.js vs loop_v5.js."""
src = open("../loop_v5.js").read()
SUB = [
 ('const W="/home/user/workspace/repro";', 'const W="/home/user/workspace/repro/pf";'),
 ('const R=JSON.parse(await sh("cat reviewer.json"));', 'const R=JSON.parse(await sh("cat reviewer_pf.json"));'),
 ('const GI="Carry out the policy-design task in the text. Return the policy name, a one or two sentence description, and the complete C++ file.";',
  'const GI="Carry out the prefetcher-design task in the text. Return the prefetcher name, a one or two sentence description, and the complete C++ file.";'),
 ('description:"The program or cache behaviour that existing policies ignore"', 'description:"The program or memory behaviour that existing prefetchers ignore"'),
 ('description:"What the policy optimises"', 'description:"What the prefetcher optimises"'),
 ('description:"State, update rules and victim rule, concrete enough to implement in 32 KiB"', 'description:"State, update rules and prefetch rule, concrete enough to implement in 32 KiB"'),
 ('const II="Work only on the IDEA for the next policy; do not write code. Propose exactly three replacement-policy ideas that differ from each other, from every listed prior work and from every idea already built. At least two must not use a PC-indexed reuse counter, recency rank, RRPV, age or OPT labels as the deciding signal. Start each from a behaviour the listed works ignore and derive signal, objective and victim rule from it. Each must be implementable with the simulator interface, must change which line is evicted often, and should plausibly keep the hit rate at or above LRU. A combination of listed works is not acceptable. Use the verifier facts to explain a causal path to more demand hits. Avoid merely guessing which way is oldest.";',
  'const II="Work only on the IDEA for the next prefetcher; do not write code. Propose exactly three prefetcher ideas that differ from each other, from every listed prior work and from every idea already built. At least two of the three must not use a per-PC stride, a next-line or stream rule, or a delta-history lookup as the deciding signal. Start each from a behaviour the listed works ignore and derive signal, objective and prefetch rule from it. Each must be implementable with the simulator interface, must change which lines are prefetched often, and should plausibly keep performance at or above IP-stride. A combination of listed works is not acceptable. Use the verifier facts to explain a causal path to "+(METHOD==="v8"?"higher IPC":"more misses removed in time")+". Avoid merely guessing the next address from the last one.";'),
 ('" Answer the assigned BRANCH QUESTION three different ways. Each idea must account for both demand gains and writeback safety. Check that the proposed signal can distinguish most sets\' candidate victims often enough to matter; mechanisms relying on rare coincidences are not acceptable."',
  '" Answer the assigned BRANCH QUESTION three different ways. Each idea must account for both the misses it removes and the cost of useless or late prefetches. Check that the proposed signal fires on enough loads, often enough to matter; mechanisms relying on rare coincidences are not acceptable."'),
 ('"\\nImplement this idea faithfully. The new signal must decide the victim in most evictions; do not fall back to recency or a PC reuse counter as the main rule."',
  '"\\nImplement this idea faithfully. The new signal must decide what is prefetched on most loads; do not fall back to a per-PC stride or a next-line rule as the main rule."'),
 ('const KEEP="\\n\\nTHIS STEP: keep the parent\'s core idea, the signal and objective the reviewer credited, as the main rule for choosing victims. Find why it loses hits and fix that: how the signal is measured, when it is trusted, how fast it adapts, what happens for lines it knows nothing about. Known techniques may support the idea but must not replace it. The robust demand hit rate score must rise: fix the phases where the verifier shows demand losses against LRU.";',
  'const KEEP="\\n\\nTHIS STEP: keep the parent\'s core idea, the signal and objective the reviewer credited, as the main rule for choosing prefetches. Find why it loses performance and fix that: how the signal is measured, when it is trusted, how fast it adapts, what happens for loads it knows nothing about. Known techniques may support the idea but must not replace it. "+(METHOD==="v8"?"The robust IPC score must rise: fix the phases where the verifier shows IPC losses against IP-stride.":"The robust coverage score must rise: fix the phases, and the accuracy, lateness or useless-fill problems, where the verifier shows losses against IP-stride.");'),
 ('if(!/^[a-zA-Z0-9./_,:-]+$/.test(TRAIN)||!/^[a-zA-Z0-9._-]+$/.test(SUFFIX))throw Error("invalid env");\n', 'if(METHOD!=="v4"&&METHOD!=="v8")throw Error("METHOD");\n'),
 ('const cli="TRAIN="+TRAIN+" SUFFIX="+SUFFIX+" ITERS="+(globalThis.ITERS||25)+" python3 ctl_v5.py ";', 'const cli="ITERS="+(globalThis.ITERS||25)+" python3 ctl_pf_v4.py ";'),
 ('const id="v5_h "+r,d="runs/v5_h_r"+r+"_"+SUFFIX;', 'const id=METHOD+" "+r,d="runs/"+METHOD+"_r"+r;'),
 ('card=await ideate(q,"v5_h",call)', 'card=await ideate(q,METHOD,call)'),
 ('instruction:"Give a policy name and description plus one or more ordered SEARCH/REPLACE blocks.', 'instruction:"Give a prefetcher name and description plus one or more ordered SEARCH/REPLACE blocks.'),
 ('await Promise.all((globalThis.REPS||[6,7,8]).map(chain));', 'await Promise.all((globalThis.REPS||["0"]).map(chain));'),
]
for a, b in SUB:
    assert src.count(a) == 1, a[:80]
    src = src.replace(a, b)
open("loop_pf_v4.js", "w").write("// GENERATED by make_loop_v4.py from ../loop_v5.js (frozen V8 loop). Do not edit by hand.\n" + src)
print(len(SUB), "substitutions")
