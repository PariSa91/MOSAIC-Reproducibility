# Measured findings

The frozen tuned L2 policy had the highest geometric-mean IPC across the six evaluation windows. The uncoordinated four-engine bundle led on training (+4.82% versus tuned L2) and transferred at −0.44%. The best configuration using both feedback channels on training transferred at −3.34% IPC and +22.40% DRAM reads relative to tuned L2. Its matched four-engine control was −0.44% IPC and +22.78% reads.

Shared request history alone helped the L1D+L2 bundle by 0.18% IPC over its independent control, with 2,105 suppressed duplicate requests. The resulting configuration was 0.51% below tuned L2 on evaluation. Shared history without another engine was inert and matched the frozen L2 reference exactly.

The stronger replacement-driven filter on tuned L2 was 7.14% slower in the aggregate, with 0.08% fewer DRAM reads. Most of its loss was on Ligra CF. There, the filter blocked 28,593 proposals, changed DRAM reads from 24,916 to 24,913, and increased L2 demand-load misses from 2,466 to 10,204. IPC decreased from 0.9315 to 0.5968. Similar memory volume reached the core with a worse demand miss profile, consistent with losing prefetch lead time. A protected LLC victim was insufficient evidence to cancel a useful L2 prefetch.

The additional page-level exchange yielded the same training IPC as the matching PC-history variant. On the training windows, the page-aware four-engine modes each recorded seven cache proposals with a recent speculative translation and one blocked walk on omnetpp. No other training workload recorded page-exchange activity. The simpler PC-history mode won the exact tie and was frozen for evaluation.
