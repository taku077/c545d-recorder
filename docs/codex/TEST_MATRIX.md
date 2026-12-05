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
| T07 | G4/R4 | isolate L/R/audio starvation while other tracks advance; actual fault mask and drain | Overall FAIL phase7 audio_empty. Phase9 audio481/481 across6 trials, actual RTSP suppression6/6 safe stops and admitted ID coverage, receiver-only candidate fresh3/3 diagnostic matches, watchdog unchanged; fault-tail policy pending. E27–E29. |
| T08 | G4/R4 | clock trust fault, output error, stale/foreign bus, failed EOS and invalid file paths | Actual Windows output-open error phase14/15 PASS (0/1 closed MP4, prior hash/decode preserved, nonrecoverable). Actual GstMessage/appsrc boundary and full session driver tests implemented 0b32473e, Windows pending; remaining current live graph clock/notification/EOS fault coverage open. E28–E30. |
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

## 2026-12-04 verified continuation (supersedes stale status text, not gates)

| Case | Exact observed scope | Remaining |
|---|---|---|
| T04/T09 | 1.28.9 stock short same-stream 180 H264/564 AAC packet hashes exact; continuous AAC 577536 samples bit-identical; default per-file PCM loses 512 samples, separate decode first1024 of later parts differs; GStreamer continuous control timeout ([47195628230](https://github.com/taku077/c545d-recorder/actions/runs/47195628230)) | strict independent playback FAIL; no metadata rewrite, no more identical control trials |
| T07 | guarded [47197180776](https://github.com/taku077/c545d-recorder/actions/runs/47197180776) and baseline [47197180946](https://github.com/taku077/c545d-recorder/actions/runs/47197180946) tested 1e001ffff86ff348578399b052dae1f0dbbde36a both FAIL overall. Actual mask1/2/4 safe drain, 464/464 guarded and 227/227 baseline admitted audio marker coverage in phases7–9; video ID coverage preserved, guarded7/9 rejected sidecar verified, phase8 candidate reopened. Guarded audio-empty last3 frames vs baseline47/48. | strict span adjacency and fault-tail disposition open; no unqualified publication; no further identical graph rerun |
| T08 | exact historical [47113680434](https://github.com/taku077/c545d-recorder/actions/runs/47113680434) dbeee163cc45856ef09d87fb1d5a198d5bcd2561 scoped output-open error phase14/15, domain conflict16–18, live-EOS diagnostic19 (unqualified tail) and recovery markers verified | integrated gate not overall PASS; production graph adapter still open |
| T10/T11 | historical actual 3600s rollover and resource baseline; recent three-epoch recovery resource snapshots (see ../P3_RESOURCE_BASELINE_20261204.md) | integrated long qualification NOT_RUN; preparation only |

The installed RC35-based 1.28.9 core-GIO product is a separate track. Its owner-confirmed functions and patched DLL identity do not qualify the next architecture. No changes to acceptance requirements or release HOLD.


## 2026-12-04 — AAC independent playback representation qualified (synthetic scope only)

| Case | Actual evidence | Remaining gate |
|---|---|---|
| T04/T09 | [47327147452/job145021119903](https://github.com/taku077/c545d-recorder/actions/runs/47327147452/job/145021119903) at e9a8c69c1d892782e7da032bf32df89bde655439: exact synthetic two-edit MP4, Windows FFmpeg7.1.1/9.1, movie timescales3000/48000, audio start offsets0/512/1024 samples; 12/12 strict cases pass, 191488 decoded samples exactly match continuous reference in each, skip_samples1024, discard_padding0, original mdat and ordered AAC SHA256 identity, video decode PASS. | Existing live splitmuxsink normal gate remains FAIL. No live replay or native muxer implementation, actual split/stop/EOS/resource/recovery regression or other-player qualification. |
| T07 | Existing scoped live closure/readback classification PASS 47321229936, retained; strict overall fault gate remains FAIL. | Must not reuse preroll across discontinuity, generation change, missing audio, fault stop, caps change, invalid predecessor or unqualified file. No publication or recovery authority changed. |

This resolves the earlier synthetic positive-offset representation uncertainty, not production acceptance. No repeated decoder matrix is required without a new material change. P2 remains OPEN; T10/T11 integrated NOT_RUN; release HOLD.


## 2026-12-04 — paired mux/split lifecycle and closed-file preservation (synthetic scope)
| Case | Actual evidence | Remaining gate |
|---|---|---|
| T04/T09 | [47336878476/job145054407085](https://github.com/taku077/c545d-recorder/actions/runs/47336878476/job/145054407085) at 61212e95ceede2cbfcc8347979a55674a0bd08d9: three actual synchronous fragments, 563 original AAC AUs, 180 H264 frames, 576512 exact decoded samples, both FFmpeg versions, 6/6. | Actual RTSP recorder and hour-duration acceptance remain unqualified. |
| T07/T08/T09 | [47347962296/job145092531338](https://github.com/taku077/c545d-recorder/actions/runs/47347962296/job/145092531338) at 65006128483dd5d2be0f993542a99dfd25a1e861: two clean same-object epochs 2/2 closed each, third explicit DISCONT refusal 2 opened/1 closed, all five closed files independently decoded (10/10 decoder cases), exact per-epoch AAC ownership/PCM, prior closed files unchanged across restart and refusal. | Fault in-progress fragment and admitted-data drain NOT qualified. Refusal unrefs original AU; not safe production preservation. No release or publication. |

Normal synthetic split/lifecycle evidence can be reused only for this exact scope. No need to repeat unchanged synthetic matrix. Strict actual recorder P2 remains OPEN, P3 integrated NOT_RUN, release HOLD.


## 2026-12-04 — actual encoder terminal localization: strict FAIL / HOLD
| Case | Actual evidence | Remaining gate |
|---|---|---|
| T04/T09 | [47353981161/job145113487375](https://github.com/taku077/c545d-recorder/actions/runs/47353981161/job/145113487375) at 04b5472c51df3a9d4cbed164366811fc33e4f411: actual AAC encoder/B-frame synthetic graph, 2 closed files, 375 original AAC AUs, 120 H264 frames, exact compressed identities, structural and independent decoding checks passed. First PCM exact both versions. Final valid190587; 98725 differing samples in valid interval in BOTH versions, FFmpeg7.1.1 +901 terminal samples even in unsplit reference, 9.1 count exact. | Strict PCM FAIL; no product integration or release. PNS cause not proven; prior narrowband control does not qualify broadband fixture. |
| T07/T10/T11 | Scoped refusal retention and restart evidence retained. | Actual worker drain and integrated qualification NOT_RUN; HOLD. |

No new CI without a materially new safe method. No acceptance threshold or quality change. No artifact.


## 2026-12-04 — same-payload AAC decoder-state localization, strict gate retained
| Case | Actual evidence | Remaining gate |
|---|---|---|
| T04/T09 | [47356556321/job145122524762](https://github.com/taku077/c545d-recorder/actions/runs/47356556321/job/145122524762) at aa65dd7bb0442ac63fa157cb6d72aa125b4d17bf: diagnostic complete4/4, actual MP4 and raw AAC valid-window PCM exactly match per corresponding decode; both decoders second-fragment error vector identical with/without container, RMS13.87 vs reference13589.36, signal-to-error59.82dB, 93639 differences, no missing valid samples, old decoder +901 tail also in unsplit. | Existing strict PCM/count FAIL, no subjective quality or all-player qualification. No additional unchanged muxer/PNS experiment. Any alternative acceptance criteria must be explicitly approved; no general error tolerance. |
| T07 | Prior scoped encoded retention and closed-file preservation PASS retained. | Bind trusted fault notice to actual worker cutoff, generation/fragment and independent file disposition; late EOS notice and nonrecoverability mandatory. Actual RTSP drain NOT_RUN. |

P2 strict OPEN; P3 integrated NOT_RUN; release HOLD. No artifact or product changes.

### 2026-12-05 — RTP pressure and clock-reject follow-up

| Gate | Result | Remaining |
|---|---|---|
| T07 / G4 | FAIL. Hosted sender→jitter input identities agree; the first measured deficit is jitter input→output. Drop notifications prove latency-limit eviction. Linux downstream hold control reproduces the mechanism. | Which Windows stage first stalls, and a bounded correction preserving continuous A/V and strict fault-file disposition. |
| G3 / clock rejection | Existing scoped P1 evidence retained. On c4e9a1d1 private refusal workflow, RT_GAP closed two fragments with EOS but strict primary-refusal gate failed. RT_RANGE now routes to the bounded admitted-data drain. | Deterministic actual RT_RANGE coverage and independent admitted-media readback. Production integration remains unqualified. |
| P3 short/offline | Audio/video admitted-readback and fragment-boundary oracle selftests PASS. | No actual one-hour/full-duration or physical clock proof. |

[Native regression 47410095156 / job 145310976056](https://github.com/taku077/c545d-recorder/actions/runs/47410095156/job/145310976056), same c4e9a1d1: overall FAIL at only STOP_PHASE_FAILURES:7 (existing accelerated-fragment audio_empty). Three-epoch normal recovery/five MP4, stop phases 1–3, left/right and one-file audio-stall readback, in-flight connect cancellation (111 µs), and explicit RT_GAP bounded closure (one file) passed. No RT_RANGE marker in this run. Native failure matches the preceding run 47374638568 phase 7.


### 2026-12-05 — RT_RANGE phase21 execution pending
Code 8546b8a5c35dab2e208b10c3d25460d50655cc2a, two CI-only files. A valid original sample is checked on a private clock copy, then a reference-only 5s shift must produce RT_RANGE, no admitted counter/clock change, bounded EOS, one independently read-back MP4, no retry. Exact readback of implementation confirmed; Windows runs [47415444792](https://github.com/taku077/c545d-recorder/actions/runs/47415444792) and [47415444787](https://github.com/taku077/c545d-recorder/actions/runs/47415444787) started automatically; neither verdict is claimed. P2 still OPEN. Normal audio appsrc peak64 with FULL37/38/5 in passing normal epochs vs peak64/FULL0 latest refusal; queue fullness alone is not root cause. Matched stock/private first-full timing remains next unresolved T07 task. Stable branch unchanged, no user diagnostics, no new release or P3 long work.



### UPDATE 2026-12-05 JST — RT_RANGE phase21 PASS; focused allowance-aware continuation
- Actual native [47415444792/job145329799718](https://github.com/taku077/c545d-recorder/actions/runs/47415444792/job/145329799718) at 8546b8a5c35dab2e208b10c3d25460d50655cc2a overall FAIL (phase7 audio_empty and phase19 LIVE_EOS_OBSERVATION). New phase21 PASS: explicit RT_RANGE reason4, closure1, one MP4, unchanged clock/admission, graphs NULL, session terminal, graphs1/probes0. Independent H26451/AAC161 decoded frames, video admitted IDs50/50 each all observed with repeats1/1 and invalid0/0; audio markers85/85, no internal holes/overlap, decoded164864 samples (+1664), no exact sample/pixel or physical sync proof. Reuse this scoped evidence; do not repeat phase21 just for confirmation. Phase19 new regression observation requires separate analysis, not assumed caused by phase21.
- Actual private refusal [47415444787/job145329798592](https://github.com/taku077/c545d-recorder/actions/runs/47415444787/job/145329798592) same tested SHA FAIL primary cutoff; secondary closure1 two MP4, encoded196 AAC/77 video preserved; admitted video76/75 IDs all observed, audio104/104 markers, zero holes/overlaps; one invalid right and repeats1/1. Nominal adjacency FAIL, not ordinary recording PASS. Both runs no artifacts.
- Owner requests one further limited Codex attempt after substantial prior allowance consumption; account-specific metrics private only. GPT remains primary; recommend GPT-6.2 Sol Low Standard if available, no guarantee of savings. Scope: matched finite stock vs private refusal mux workload and first-full/processing delay before jitterbuffer eviction, evidence-backed targeted fix and affected CI if feasible. Reuse prior P1/RT_RANGE/short P3 evidence; no blanket P2 completion demand, no long P3, no unbounded retries, no host action or release. Preserve progress early. P2 OPEN; stable unchanged by this documentation update.

### 2026-12-05 — matched mux startup control and regression

| Gate | Result |
|---|---|
| P2 startup pressure | PASS in hosted comparison after 37cc8d15. Stock/private/refusal zero measured RTP loss, two ordinary controls decoded 3 files each; pre-fix samples first saturated audio appsink before mux startup. |
| Actual refusal / T07 | Primary refusal, bounded closure and WIRE/admitted marker retention PASS on 37cc8d15 (113/113 video each, 188/188 audio). Overall FAIL on unchanged nominal adjacency (-10.667 ms), decoded per-track endpoints/overlap zero at observed boundary. Phase7 AAC-empty case remains open. |
| Phase19 / G4 | Prior attempt exited with pre-activation RT_GAP before injection; common startup symptoms do not prove the same cause. Shared native worker not changed or rerun. Phase21 PASS retained. |


### UPDATE 2026-12-05 JST — nominal boundary definition localized against exact upstream source
- GPT resumed after Codex at 2850559f46c65e67a994db7ee08a113de603f3cd; stable e491eb85d82051357a531beda0eb27d0df43b305 confirmed identical. Actual [47421083149/job145349471070](https://github.com/taku077/c545d-recorder/actions/runs/47421083149/job/145349471070) FAIL only nominal adjacency in refusal arm; second job skipped. All six observed video RTP extents 744/744, 734/734, 607/607 per arm at four taps; primary cutoff=1, closure=1, immutable two MP4, video IDs113/113 per side, audio188/188 markers, repeats1/1, invalid0/0, no internal audio holes/overlaps. Numeric artifact15888630740 nonexpired, digest63ab947c48aa166ffa9872289b6137dd20e1908da3ab3ae2adfa309b6fa71f7d, expiry2026-12-12 05:43:48 JST; no media artifact, durable private preservation unverified.
- Exact upstream GStreamer 1.28.9 source fetched via GitHub: https://github.com/GStreamer/gstreamer/blob/1.28.9/subprojects/gst-plugins-good/gst/multifile/gstsplitmuxsink.c lines1275–1312 update_output_fragment_info computes offset=out_fragment_start_runts-out_start_runts and duration=max(ctx.out_running_time_end-out_fragment_start_runts) across ALL streams. Inspected the private patch chain (actual_encoder_split, prefix_preserve, split_qtmux_handoff, qtmux_preroll); no matching modification to this splitmux duration/offset routine. Official https://gstreamer.freedesktop.org/documentation/multifile/splitmuxsink.html states splitting is driven by video if present. Upstream Nov19 2026 commit https://repo.or.cz/gstreamer.mirror.git/commit/8389b6aebd1e870f5153f10cf183a1c338d92041 explicitly distinguishes longest-stream fragment-duration from added reference-duration for HLS; no need to upgrade or backport for current diagnosis.
- Existing log exact nominal fragment0 offset0 duration4010666666 ns; fragment1 offset4000000000 ns duration3600000000 ns. fragment_timing_report compares next offset against previous offset+max-stream duration. Independent decoded global-coordinate video end/start4000000000/4000000000 ns, audio end/start4010666667/4010666667 ns, both delta/overlap0. Nominal delta -10666666 ns matches audio end beyond video boundary within 1 ns rounding (512 samples at48kHz). Thus nominal span overlap is explained by mixed reference definitions; not evidence of actual same-track overlap/gap. Decoded per-track continuity and marker coverage are scoped; not full PCM/pixel identity, physical sync or normal recording approval. The comparison uses nominal offset + local decoded PTS, not independent physical clock. No raw MP4 re-read in this turn; retained CI logs only.
- No gate relaxation or recorder/code changes, no new CI. Existing strict nominal adjacency remains FAIL pending owner-approved semantic correction. Candidate gate design: preserve sequential fragment IDs/paths/hashes, strictly increasing offsets, verify reference-track offset against independently measured reference boundary, account for nominal all-track extent with known rounding, independently verify same-track end/start/coverage/identities and reject actual gaps/overlaps or missing evidence. No generic +/- tolerance, no fabricated audio or time shift. Do not automatically qualify audio_empty phase7 or strict PCM gate; retain separate phase19 startup fault analysis. Next independent approved work can port bounded ID logging to shared native CI fixture and targeted phase19 verification, or review boundary contract correction with owner. P2 OPEN, P3 long NOT_RUN, no host actions, production, release, merge, or further Codex task.
