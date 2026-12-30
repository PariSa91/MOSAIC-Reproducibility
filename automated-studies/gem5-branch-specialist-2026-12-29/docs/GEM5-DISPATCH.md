# Native gem5 dispatch branch diagnostic

The official gem5 v24.0.0.0 prebuilt measured the same deterministic x86 guest `dispatch` code with seed 1, 5,001 warmup loop iterations and 20,000 measured loop iterations. The committed instruction count was exactly 582,638 for each case and checksum `5f42149bd0596f04` matched. The stock reference used the default Tournament direction predictor, the native simple indirect-target predictor, the same return address stack and branch target buffer, and the same cache and memory settings. This is one application diagnostic from the broader branch-garden sweep.

| Direction predictor | ROI cycles | IPC vs. stock | Committed direct conditional misses | Committed indirect call misses | Squash entries examined |
|---|---:|---:|---:|---:|---:|
| Stock Tournament | 527,747 | 0.000% | 11 | 13,800 | 764,845 |
| Local | 549,076 | −3.885% | 2,502 | 13,800 | 709,260 |
| BiMode | 549,108 | −3.890% | 2,504 | 13,800 | 709,324 |
| TAGE | 527,668 | +0.015% | 4 | 13,800 | 764,891 |
| TAGE-SC-L 8 KiB | 519,473 | +1.593% | 90 | 13,800 | 646,947 |
| TAGE-SC-L 64 KiB | 521,330 | +1.231% | 340 | 13,800 | 632,862 |
| Multiperspective perceptron 8 KiB | 550,526 | −4.138% | 2,663 | 13,800 | 706,769 |
| Multiperspective perceptron TAGE 8 KiB | 518,925 | +1.700% | 73 | 13,799 | 645,376 |
| Multiperspective perceptron TAGE 64 KiB | 521,278 | +1.241% | 182 | 13,800 | 654,071 |

The 8 KiB TAGE hybrids reached higher IPC with more committed direct-conditional misses and nearly unchanged committed indirect-call misses. The simulator's squash routine examined about 15% fewer instruction entries with each hybrid. These counters describe an association. In the short 1,024-iteration smoke ROI both 8 KiB hybrids were slower than Tournament, so the measured gain is specific to the longer ROI. The variants are existing gem5 algorithms with different hardware budgets. The separate custom context chooser is evaluated in ChampSim.

The target table recorded tag hits on nearly every lookup. Between 13,799 and 13,800 of 20,000 committed indirect calls were mispredicted. The three initialization-heavy graph attempts timed out and 15 unstarted graph and stream jobs were deferred. Data and raw simulator statistics are in `gem5-runs/branch-directions-v24-0`. The complete nine-row diagnostic counter extraction is `gem5-direction-dispatch-complete.csv`.

## Indirect target table control

The separately matched indirect sweep holds the Tournament direction predictor fixed. Disabling the indirect unit raised committed indirect-call misses from 13,800 to 18,268, while direct conditional misses remained at 11 and IPC fell from 1.104010 to 0.904349. Hashing the indirect table by branch PC alone produced 45,901 tag hits in 45,901 lookups and the exact same committed misses, instructions and cycles as disabling the unit. The stock history-indexed table saw 36,120 tag hits from 36,121 lookups. Context-sensitive target selection accounts for useful target predictions that the tag-hit count does not identify.

| Indirect target setting | ROI cycles | IPC vs. stock | Committed indirect-call misses |
|---|---:|---:|---:|
| Stock | 527,747 | 0.000% | 13,800 |
| Explicit default instance | 527,747 | 0.000% | 13,800 |
| Disabled | 644,262 | −18.085% | 18,268 |
| Branch PC only | 644,262 | −18.085% | 18,268 |
| Target history without global outcome history | 532,862 | −0.960% | 14,136 |
| 1,024 sets with three-target history | 515,434 | +2.389% | 13,239 |
| 256 sets with six-target history | 510,689 | +3.340% | 13,042 |

Extending the target history from three to six addresses changes the target-selection context at the same table capacity, and here it gives a larger gain than quadrupling the set count. These one-seed development results nominate the six-target setting and the 8 KiB MPP-TAGE direction predictor for matched individual and composed checks. The seeds and both ELF hashes are frozen in `gem5-dispatch-confirmation-protocol.json`. The original generic binary timed out during initialization-heavy graph controls. Graph and stream indirect cases were recorded as deferred.
