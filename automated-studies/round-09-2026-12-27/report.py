from run import *
import pandas as pd,numpy as np
def pct(x):return '—' if pd.isna(x) else f'{x:+.3f}%'
def main():
 n=pd.read_csv(D/'selected.csv');v=pd.read_csv(D/'verified-jobs.csv');s=pd.read_csv(D/'geomean.csv');a=pd.read_csv(D/'by-workload.csv');pr=pd.read_csv(D/'proposals.csv');t=pd.read_csv(D/'training-counters.csv');test=pd.read_csv(D/'test-counters.csv');p=pd.read_csv(D/'parity.csv')
 lines=['# MOSAIC Search Round 09 — 2026-12-27','','## Setup and outcome',
 'Full ChampSim simulation, not replay. 512 KiB, 16-way, 64-byte lines, one core, no prefetch. 200k warmup, 2.2M ROI instructions; ratios computed from exact instructions/cycles. ChampSim c411b88755a341f4795993c194b76071e4fbdc55 with archived reporting repair and native reference ports. R8 predecessor and nested continuation history verified. All mechanisms supplied by experimenter; no LLM inference, no model prompts or responses exist for this round. Reviewer-style pre-outcome grade 2/3, not a claim of priority or strong independent novelty.',
 f'{len(v)} planned simulator jobs; status: {v.status.value_counts().to_dict()}. {int(p.parity.sum())}/{len(p)} typed vs native LRU parity checks. UBSan unit test passed. Counter accounting and log/input binary hashes checked. Three frozen fresh-to-local-study windows (wrf, libquantum, another cactu phase), three reused development windows; training on mcf, canneal, cactu_s3477. Three search seeds, shared 18-candidate catalog, 14 proposals + common initial observation per search arm. Runtime three fixed test seeds; deterministic reference repeats are not independent physical trials.',
 '', '## Training nominations','| Search seed | MOSAIC | Performance-only | Nearest | Random | MOSAIC training score |','|---:|---|---|---|---|---:|']
 for seed,g in n.groupby('seed'):
  h=g.set_index('arm');lines.append(f"| {seed} | {h.loc['MOSAIC','id']} | {h.loc['Control','id']} | {h.loc['Nearest','id']} | {h.loc['Random','id']} | {h.loc['MOSAIC','score']:.8f} |")
 lines+=['','## Matched IPC changes','Each aggregate is equal-weight geometric mean of paired ratios on defined workload/seed rows. Reference ports are the archived implementations; all methods use matched simulator configuration. Off, Signature, Age, Joint and Ungated are selected-parent ablations.','| Panel | Arm | Complete | vs LRU | vs SHiP++ | vs Hawkeye | vs R8 | vs Control | vs Off |','|---|---|---:|---:|---:|---:|---:|---:|---:|']
 for _,r in s.iterrows():
  lines.append('| '+' | '.join([r.window,r.arm,f'{r.complete}/{r.expected}']+[pct(r['ratio_'+k]) for k in ['LRU','shippp','hawkeye','R8','Control','Off']])+' |')
 lines+=['','## Selected MOSAIC per workload','| Panel | Workload | Mean IPC | vs LRU | vs R8 | Demand hit | Total hit |','|---|---|---:|---:|---:|---:|---:|']
 for _,r in a[a.arm=='MOSAIC'].iterrows():
  lines.append(f'| {r.window} | {r.app} | {r.mean_ipc:.6f} | {pct(r.ratio_LRU)} | {pct(r.ratio_R8)} | {r.demand_hr:.3f}% | {r.total_hr:.3f}% |')
 lines+=['','## Resident-interval observations (includes warmup)','Each sampled full-fill interval observes 16 resident-line outcomes; repeated exposures and shared state are correlated. Positive is at least one demand hit since the preceding full fill (or insertion). This is not a counterfactual eviction label. R8 ticket return counts and these observations have different denominators.','| Panel | Workload | Sampled intervals | Observations | Positive exposures | Nonneutral committed choices |','|---|---|---:|---:|---:|---:|']
 selected=n[n.arm=='MOSAIC'];x=test.merge(selected[['runtime_seed','id']],on=['runtime_seed','id'])
 for (w,app),g in x.groupby(['window','app']):
  lines.append(f"| {w} | {app} | {g.counter_lifeSampled.sum():.0f} | {g.counter_lifeObservations.sum():.0f} | {g.counter_lifePositives.sum():.0f} | {g.counter_lifeNonneutral.sum():.0f} |")
 lines+=['','## Mechanism similarities (not v1 code cosine)','| Controller | Mean cosine | <0.55 | >=0.78 | Missing training measurement |','|---|---:|---:|---:|---:|']
 for arm,g in pr[pr.step>0].groupby('arm'):
  lines.append(f'| {arm} | {g.cosine.mean():.5f} | {(g.cosine<.55).sum()}/{len(g)} | {(g.cosine>=.78).sum()}/{len(g)} | {g.score.isna().sum()} |')
 lines+=['','All methods and trajectories shown, no interpolation, smoothing or fitting to the prior paper. This is a categorical mechanism cosine only; local controllers are not reproductions of full AlphaEvolve, FunSearch or GoT.','',
 '## Hardware cost estimate',
 'Joint table 2048 x 8 bits = 2 KiB; signature only 512 B; age only 4 B. Per-line interval bit 512 x 16 = 1 KiB; 64-bit seed and fill index needed (fill index already inherited); joint incremental storage approx. 3 KiB plus sampler logic, not including prior metadata. Candidate selection reads one table entry per way; sampled fill makes 16 read-modify-writes (mean ~4 updates/full fill under uniform 1/4 sampling), with possible same-key collisions. An actual hardware design may serialize or bank these. No latency, area or power synthesis. Host counters and object size are separate.',
 '', '## Conclusion']
 f=s[(s.window=='fresh')&(s.arm=='MOSAIC')].iloc[0]
 off=s[(s.window=='fresh')&(s.arm=='Off')].iloc[0]
 j=s[(s.window=='fresh')&(s.arm=='Joint')].iloc[0]
 lines += [f"Selected MOSAIC fresh panel: {pct(f.ratio_LRU)} vs LRU, {pct(f.ratio_shippp)} vs SHiP++, {pct(f.ratio_hawkeye)} vs Hawkeye, {pct(f.ratio_R8)} vs R8, {pct(f.ratio_Control)} vs matched performance-only and {pct(f.ratio_Off)} vs no resident-feedback. No claim of independent originality or novelty-guided performance advantage if selectors converge. Inspect per-workload outcomes and ablations before interpreting pooled means.",
 "Milestone criteria require >=2% vs LRU, >=0.5% vs both stronger baselines and matched performance-only, and identifiable distinct mechanism contribution on fresh workloads. Any apparent wins outside the frozen primary contrast are exploratory. All outcomes retained.",
 "Next: use progress-aware, clock-normalized event credit rather than equal hit flags: e.g. demand miss latency/stall-weighted reuse signals with identical fixed-price and feature controls. Freeze new workloads and compare matched controls; inherited gains are not credit-assignment gains."]
 (D/'RESULTS.md').write_text('\n'.join(lines)+'\n')
 print('\n'.join(lines))
if __name__=='__main__':main()
