# P3/T11 — existing resource baseline, 2026-12-04 JST

Preparation only; not new recording qualification or a resource threshold.

## Actual historical hour test

[46246742545/job141295544723](https://github.com/taku077/c545d-recorder/actions/runs/46246742545/job/141295544723) completed SUCCESS, tested SHA 9893d6ed0c4b7f9b895a31fb4176e62f19fbc93b. Live 3840.065 s, 3600 s split while live, two fragments independently decoded, camera-free historical experimental configuration. Read the actual job for exact runtime provenance before any matched comparison.

| Window | PrivateUsage delta (KiB) | Handles delta | elapsed (s) | CPU time (s) |
|---|---:|---:|---:|---:|
| 0–16 min | 3640 | -2 | 960.030 | 354.671875 |
| 16–32 min | 908 | -1 | 960.015 | 363.703125 |
| 32–48 min | 808 | +1 | 960.014 | 360.328125 |
| 48–64 min | -1412 | 0 | 960.006 | 359.65625 |

Late 32 min: PrivateUsage -604 KiB, handles +1, private VM commit -608 KiB. Start/end live handles223/221; private412024832/416063488 B; after graph NULL private35840000 B, handles184. Live CPU time1438.359375 s /3840.065 s = ~37.46% of one logical core (not total host CPU utilization). Short stabilization evidence, not proof of zero leak or final build performance.

## Current short recovery reference

Same test commit 1e001ffff86ff348578399b052dae1f0dbbde36a, three recovery epochs within one process in each run; exact runtime uses stock-1.28.9 frozen dual-input compatibility fixture, not installed core-only product. Overall CI FAIL; recovery marker PASS only.

| Run | Epoch | PrivateUsage (B) | Handles | Working set (B) |
|---|---:|---:|---:|---:|
| Guarded 47197180776 | 0 | 5136384 | 147 | 11956224 |
| Guarded | 1 | 34902016 | 181 | 26689536 |
| Guarded | 2 | 34074624 | 183 | 24440832 |
| Guarded | 3 | 35098624 | 183 | 16003072 |
| Baseline 47197180946 | 0 | 5255168 | 147 | 12070912 |
| Baseline | 1 | 34643968 | 181 | 27967488 |
| Baseline | 2 | 35815424 | 183 | 25952256 |
| Baseline | 3 | 37052416 | 183 | 17383424 |

Epoch1→3 PrivateUsage +192 KiB guarded, +2352 KiB baseline; handles +2 each. These graph teardown checkpoints, not fixed-time active recording samples or matched leakage rates; do not extrapolate to hours. No raw process IDs or private paths retained. Sources [guarded job144578524986](https://github.com/taku077/c545d-recorder/actions/runs/47197180776/job/144578524986), [baseline job144578430805](https://github.com/taku077/c545d-recorder/actions/runs/47197180946/job/144578430805).

## Final qualification rule

Reuse this reference; no additional historical baseline rerun. Once the exact new candidate and short gates are qualified, combine actual 3600s rollover, source/decoded A/V identity, resource time series, recovery and teardown where feasible. Record exact runtime, warm-up and per-interval resource changes, CPU denominator, missing samples and queue/handle types. Do not infer a production limit from these historical measurements; numeric acceptance and user-visible fault disposition require review. Integrated T10/T11 NOT_RUN. Existing stable product's P5 remains independent; no new user diagnostic request.
