# Value-prediction specialist results

Two LLM-authored proposal rounds measured 81 training cases over three training inputs. 90 held-out measurements followed frozen selection, across five streams and three feedback lags.

The training-selected design is **shared-pending-6**. The strongest preregistered single-mechanism baseline on training is **address-last-3**. At lag 32 their training risk scores were 248.34 and 178.76, respectively.

| Held-out lag 32 | Correct coverage | Precision | Correct / wrong | Correct address-producing predictions | Risk score |
|---|---:|---:|---:|---:|---:|
| address-last-3 | 31.32% | 100.00% | 1,002,377 / 0 | 100,669 / 1,063,043 (with 0 wrong) | 313.24 |
| shared-pending-6 | 27.10% | 99.62% | 867,254 / 3,324 | 91,611 / 1,063,043 (with 216 wrong) | 258.55 |

## Workload details at lag 32

| Workload | Selected correct coverage | Baseline correct coverage | Selected precision | Baseline precision |
|---|---:|---:|---:|---:|
| bytes-c | 36.41% | 39.68% | 98.84% | 100.00% |
| dict-b | 6.05% | 8.96% | 99.90% | 100.00% |
| graph-b-walk | 22.16% | 24.34% | 99.88% | 100.00% |
| index-c | 31.65% | 39.99% | 99.85% | 100.00% |
| wine-knn | 39.23% | 43.66% | 99.97% | 100.00% |

The risk score weights each correct prediction +1 and each wrong prediction −12, divided by observed loads in each stream and multiplied by 1,000. Coverage and precision in the first table pool equal-length traces and retain abstentions.

These are selected native load values from graph, text, feature-distance and index kernels. The majority of sampled evaluation addresses are in immutable arrays, which explains the strong address baseline and limits its generality. The graph traversal in training also reads a mutable visited array. The replay omits separate store events and has no store invalidation predictor.

The predictor sees resolved ground truth after a fixed lag measured in observed loads. The marked address-producing counts are an optimistic bound on opportunities among explicitly instrumented producer loads. They exclude modeled instruction readiness, rollback, resource contention and critical paths. No IPC is reported for this experiment.

The 512-entry predictor state is bounded, with in-flight tickets recorded separately. The pinned ChampSim input format contains PCs, register IDs, addresses and branch results and lacks values. Same-simulator integration requires value-bearing joint traces.

PLAN.md, LLM-R2.md, round1-feedback.md and round2-feedback.md record the protocol and feedback used by the specialist. Source inputs and hashes are in inputs/manifest.json.
