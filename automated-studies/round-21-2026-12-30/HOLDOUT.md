# Pre-confirmation archival check

The initial input selection selected records [24M,27M) for Triangle and
Components-Shortcut. The recovered Round 13 manifest puts the earlier
Components-Shortcut window at [20M,25M), so the initial slice would overlap.
Round 6 reserves Triangle [120M,122.5M) and records earlier Athena use at
0–100M. Before running any confirmation job, move both Ligra targets to
[125M,128M). The failed workspace download and the downloaded but unused slices
are recorded separately. CF keeps [48M,51M) after Round 20's [45M,48M) window.
Both Ligra workload families have historical exposure. The current windows
are reserved from development and avoid the identified earlier ranges.
Development candidates, seeds, score and selection rule are unchanged.
