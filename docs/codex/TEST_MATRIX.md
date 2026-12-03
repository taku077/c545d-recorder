# 検証ケース・要求トレーサビリティ v1.1
Status: test design only. No new recorder tests executed by this document. Exact current baseline EVIDENCE. PASS is limited to the described run/identity; do not turn inherited evidence into candidate release approval.

| Case | Gate / requirement | Fixture and assertion | Existing status / next |
|---|---|---|---|
| T01 | G0/R6 | exact SDK 1.28.8 MSVC x64 reference, frozen DLL hashes, dependency/export parity, package tamper refusals | isolated evidence; exact final package pending |
| T02 | G1/R2 | three source markers, 2560x720@15, left/right identity, stream1 AAC mono48k, QP24 medium config, all MP4 independently decoded | short E3 pass; final integrated pending |
| T03 | G2/R3 | independent known source-clock pairs, signed initial/end/max/percentiles, missing coverage, drift; reject backward/conflict/unknown | short E3 pass known pairs, full truth incomplete |
| T04 | G2/R3 | AAC priming/reset vs rollover, independent marker/audio content and PCM census; no per-file unconditional trim | prior short evidence, full duration pending |
| T05a | G3/R4 | actual explicit stop before clock qualification | PASS (hosted fixture); no admission, no MP4, both graphs NULL |
| T05b | G3/R4 | actual explicit stop while qualified startup still draining | Consolidated phase2 Windows PASS twice:32/32/54,44/43/73 admitted ID coverage, EOS and prior hashes; repeat/invalid rows reported. Earlier marker-dependent failures preserved. G3 open. E26–E27. |
| T05c | G3/R4 | actual active stop before first split | PASS (hosted fixture); one fragment open and zero closed at stop; one valid MP4, all 32/32 video identities read back |
| T05d | G3/R4 | actual active stop after rollover | PASS (hosted fixture); 8ad0be25 runs 46930509021 and 46930560251, three final fragments each and earlier file hashes unchanged |
| T05e | G3/R4 | stop during retry wait/probe/ready-to-resume | PASS for the coordinator: real GIO CONNECT handshake cancelled after the loopback peer read the request and before reply; stop after a reserved generation blocked graph claim. P1 backoff/ready also PASS. Production RTSP startup adapter and GUI cancellation NOT_RUN. |
| T05f | G3/R4 | new explicit Start after stop, different session and path, no implicit retry | PASS for controller/hosted fixture: unique session ID, stale Stop rejected, explicit fresh worker with separate path and unchanged prior hashes. Production GUI Start and namer binding NOT_RUN (P4 integration). |
| T06 | G4/R4 | two synthetic server disconnects, same process, seal prior generation, new trusted timing, no path reuse | PASS hosted graph with shared P2 driver, two real loopback outage recoveries in one process, five independently decoded files, existing identity/content gates. 130 simulated sealed recoveries in driver test; continuous production adapter NOT_RUN. |
| T07 | G4/R4 | isolate L/R/audio starvation while other tracks advance; actual fault mask and drain | Overall FAIL phase7 audio_empty. Withholding L/R/hourly audio PASS; phase9 audio406/406 windows across5 runs. Actual RTSP suppression3/3 safe drain and independent classification, all admitted L200/R200/audio276 IDs, runtime mask0/0/4; receiver candidate pending fresh Windows test. E22–E27. |
| T08 | G4/R4 | clock trust fault, output error, stale/foreign bus, failed EOS and invalid file paths | NOT_RUN for integrated matrix. Bus/fragment negatives, incomplete drain rejection and no reuse PASS at component level. Actual native clock-domain fault/output error matrix pending. |
| T09 | G5/R2,R3 | accelerated 4s fragments, all IDs and independent decoded intervals, no gap/reversal or overwrite | E3 pass for reported conditions; physical/full timeline incomplete |
| T10 | G5/R2,R3 | real3600s split in strict continuous worker with independent A/V truth | E2 65min raw PTS only; new combined NOT_RUN |
| T11 | G6/R1,R5 | warm CPU/private/handles/threads/queue slope and cleanup across continuous and recovery, matched baseline | E1/E2/E4 separate scopes, integrated NOT_RUN |
| T12 | G7/R5 | 60s collection,72h/7d schedule, gaps, quotas, privacy, report/stop contention, read-only overhead | limited v0.4.2 CI qualification; host transition NOT_RUN |
| T13 | G8/R6 | existing GUI/settings/namer, exact package, side-by-side upgrade/rollback, no overwrite, no exposed secret | prior stock GUI evidence; new candidate pending |
| T14 | G9/R1–R6 | approved real Win10/C545D, true left/right/A/V, real-hour close, start/stop/restart, 72h monitor | NOT_RUN |
| T15 | G10/R6 | owner reviewed all applicable results, exact release hashes and limitations | HOLD |

## Order and evidence reuse
P1: T05a–f only and affected T02/T06 regression. See E11/E12 and [Windows job](https://github.com/taku077/c545d-recorder/actions/runs/46932903014/job/143646484260) for exact result on 81b12baf42b6770a24ea671a3ebf9ca41b694b9b. Do not interpret previous finite EOS as T05. The prior ChatGPT denial is historical. Codex workflow edit/push/CI succeeded on 8ad0be25. Use the normal authorized path and record any new denial.
P2: controller and hosted graph wired; [final Windows evidence](https://github.com/taku077/c545d-recorder/actions/runs/46934398570/job/143651919433) at 017f6674f717b1991aaa0d62a333408bd9983603. T07 and integrated T08 remain open; P3: T02–04/T09–11, combined long workload once when candidate ready; P4: T01/T12/T13 and relevant regression; P5/P6: T14/T15. Existing evidence may be reused only for unchanged component/dependency/scope; explicitly record why. No mass triggering historical workflows. 
Every case report: exact commit, environment/runtime, command or job ID, input truth and workload, expected/actual, positive/negative coverage, admitted/missing/unpaired, numeric metrics, limitations, status. Keep test-specific thresholds separate from production acceptance. If a fixture lacks evidence, INCOMPLETE; if blocked, BLOCKED; not pass. 
Resource and physical sync values still TBD. Propose thresholds after matched baseline and measurement uncertainty, then owner approval. Goal is no unbounded trend, not arbitrary zero-byte growth after startup. No unnecessary new host measurement.
