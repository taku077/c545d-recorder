# C545D — AI-independent development transfer / 開発引継ぎ入口

Technical snapshot: 2026-12-02 JST. Development is paused; documentation and preservation only until the owner authorizes resumption. No production deployment. Release HOLD.

## 1. 読む順番と再開地点

- Repo: https://github.com/taku077/c545d-recorder
- Active PR (keep open, do not merge merely for transfer): https://github.com/taku077/c545d-recorder/pull/62
- Branch: investigate/c545d-status-only-monitor-20261120
- Frozen pre-transfer HEAD: 022af0b637032c720731e1eb29bd11b2c0a354bf
- Last code commit: 43fdfd5dc0c97f8bf49b0590e7eb9c9048faf129
- Live index: [ACTIVE_HANDOFF](https://github.com/taku077/c545d-recorder/blob/main/docs/ACTIVE_HANDOFF.md)
- Full frozen history: [HANDOFF_CURRENT](https://github.com/taku077/c545d-recorder/blob/022af0b637032c720731e1eb29bd11b2c0a354bf/docs/HANDOFF_CURRENT.md) (~336k characters, 135 UPDATE headings at snapshot).

Read live index, actual PR HEAD, recent code commits and exact Actions job logs. The main branch alone is not the development state. Snapshot refresh workflows do not prove recorder success; documentation-only commits need not run recorder tests. If a new HEAD exists, verify its changes before using it. Never assume all historical notes are current.

## 2. Requirements / owner-approved development policy

Windows 10, Tapo C545D, continuous unattended 24/7 recording, stream1 wide left and stream6 tele right combined into one MP4 stream. 2560x720, 15fps, x264 medium QP24, AAC mono48kHz target192kbps, 3600s MP4 rollover, avdec_h264 preferred. Preserve frame and audio quality, continuity, synchronization, safe EOS, restart and existing naming. Changes to these requirements require technical evidence and owner approval.

Main problem: CPU/private memory/handle growth. Periodic forced restarts are not a root fix. No live DLL replacement, forced handle close or unauthorized registry changes. Do not publish private camera credentials, RTSP endpoints, raw recordings, unredacted host logs or ETLs. Keep secrets outside source and CI logs.

Owner workflow: use existing reports and source first, then isolated tests, comparison, regression, Windows CI. Only request host-specific measurements that cannot be performed elsewhere. Combine necessary long measurements into one automated collection, with automatic analysis and minimal user operations. Do not repeatedly ask for sequential four-hour tests or rerun solved experiments. Distinguish confirmed facts, hypotheses, incomplete evidence, synthetic vs physical camera verification and production readiness. Use verified source URLs and job IDs. Update handoff after progress. Develop in a branch/PR; never promote an unqualified candidate.

## 3. Current evidence and known limitations

Latest verified native Windows job [46892919199/143501537714](https://github.com/taku077/c545d-recorder/actions/runs/46892919199/job/143501537714), SUCCESS on 43fdfd5d. This is ordinary --multi-final, not active external stop. Same PID4964, two recoveries, five independent MP4 decodes, three sealed generations; admitted L/R/A 162/162/270,165/165/275,158/158/263. Known pairs 162/165/158, unpaired 2/1/1; max synthetic source-clock skew 14.6738/13.9143/16.7527ms, zero known pairs above one 15fps frame. First fault right invalid1; final epoch 60/60/39 rows and 316/316 admitted video identities, missing/extra/reverse/invalid0, repeats1/1. No global mux timeline, full A/V or physical sync proof. Audio queue observed peaks64 each, live FULL attempts0/0/12 (not losses). Post-cleanup private bytes36831232/35614720/34082816, handles187/189/189. Stop-backoff26us; stop-resume blocked=1. This is a short regression, tenth consecutive verified multi-fragment pass in the series, not indefinite operation.

Prior evidence:
- Main GLib/GIO2.82.4 cycle/UTF-16 duplication candidates: isolated Windows large improvements (historical ~96.29% on one baseline, not a universal percentage); frozen DLL/hash/ABI-specific validations documented. Do not assert zero leaks or that real PC has received new candidate. See full history and docs/CORE_GIO_CANDIDATE_SAFETY_GATE.md, docs/CORE_GIO_SDK_1288_REFERENCE.json, docs/C545D_MEMORY_CLASSIFICATION_EXIT_GATE.md.
- Actual paced 65min synthetic RTSP rolling with raw receiver PTS (None), [run46844500485](https://github.com/taku077/c545d-recorder/actions/runs/46844500485/job/143333200231), distinct from strict reference-clock short worker. Warm private net +3116KiB from60 to3900s; handles738 after600s, CPU ~38% one logical core. No proof of zero leak, strict long sync, or physical camera sync. Preserve original detailed result.
- Audio cutoff backpressure: appsrc8->64 candidate, existing 256KiB cap, no codec change. [before](https://github.com/taku077/c545d-recorder/actions/runs/46883011104/job/143466741322) and [after](https://github.com/taku077/c545d-recorder/actions/runs/46884078777/job/143470483298). Mean decoded fault-tail audio deficit1085.3125->109.145834ms (~89.94% reduction; separate runs, not paired controlled trial). Remaining tail related to admission coverage and video EOS extension; not a 1s content-sync offset. Do not blindly enlarge buffers or trim valid video.
- AAC priming ~1024 samples/21.333ms; Linux short tests indicate no accumulation at mux rollover, independent decoder overlap transient distinct from encoder reset. Correction candidate not production integrated. No unconditional per-file trim.
- Windows tail observer localized occasional invalid side ID to compositor at EOS. Preserve valid frames; do not hide by trim or stale repeat. Linux independent isolated-stall graph sealed9 MP4 and preserved392 admitted video IDs, not actual native Windows stall branch.
- Real PC submitted 72h diagnostic report 2026-11-30; preserve original separately and locate its analysis in history. Original ZIP not verified available in current chat retrieval. Do not request remeasurement just because the next AI lacks the file.

## 4. Source map (not exhaustive)

| File | Function |
|---|---|
| Record.ps1 | Existing production launcher; strict new worker not integrated |
| tests/c545d_native_sr_latch_recovery_ci.c | Hosted-only strict reference-clock RTSP worker, drain, recovery, bounded audio and per-track monitoring |
| tests/c545d_reference_retime_model_ci.h | Reference timestamp mapping |
| tests/c545d_native_retime_admission_ci.h | Transactional admission |
| tests/c545d_native_start_drain_ci.h / c545d_native_drain_eos_ci.h | Qualified startup ownership and EOS |
| tests/c545d_native_graph_v2_ci.h | CI graph |
| tests/c545d_native_tail_observer_ci.h | Bounded tail observation |
| tests/c545d_native_short_content_ci.c | MP4 independent readback |
| tests/c545d_native_strict_id_audit_ci.py / c545d_native_multi_id_audit_ci.py | Source identity/timing census |
| native/recorder/c545d_epoch_gate.h | Lifecycle and generation |
| native/recorder/c545d_fragment_gate.h | Sequential file identity |
| native/recorder/c545d_bus_gate.h | Owned bus sources, EOS |
| native/recorder/c545d_retry_policy.h | Retry scheduling |
| native/recorder/c545d_track_progress.h | Independent track progress |
| .github/workflows/c545d-native-sr-latch-recovery-ci.yml | Main short strict Windows integration CI |

Also read docs/C545D_CONSOLIDATED_WIN10_ACCEPTANCE_PLAN.md, docs/C545D_RECORDER_DIAGNOSTICS_RC_GATEBOARD_20261124.md, docs/SYNC_ARCHITECTURE_COMPARISON.md and the full handoff for previous diagnostics. At frozen HEAD PR changed 942 files, including 366 workflows; use commit history and specific purpose rather than reading or running everything at once.

## 5. Explicit unfinished release gates / next tasks

1. **Actual active external stop**: worker includes --operator-stop-final and early-stop handling (43fdfd5d). Existing workflow only invokes --multi-final and separate --stop-test (retry stop). Parent workflow change that would send private stop request was rejected by previous integration safety checks and was not applied. Exact trigger unknown. Not a demonstrated GitHub quota issue. No claim of active, preactivation, or startup-drain external stop execution. Do not count finite frame-limit EOS as external stop. Use only an authorized normal testing path and verify actual request, admitted sample preservation, EOS, output integrity, resource cleanup, no unintended resume. Treat early cancellation without MP4 separately from safe sealed stop.
2. Continuous worker: remove fixture-only 150s/three epochs/finite source and 90s/64 retry limits for actual deployment, while keeping bounded startup, per-track progress, EOS and fault handling. Retry policy supports zero budgets but production loop is not connected. Handle cancellation through all session phases; current resume lock does not protect later graph construction. Actual Windows isolated-stall branch remains untested.
3. GUI/launcher and safe file naming, runtime/SDK compatibility, production integration of verified GLib/GIO candidate. Do not mistake standalone passing tests for full integration.
4. Strict reference-clock long recording and actual 3600s rollover with new integrated worker, full evidence of audio/video timeline and resource trends, then necessary Windows10 real-camera verification and diagnostic updates. 4s accelerated split does not replace real-hour qualification. Actual host only after automatic gates.
5. Release HOLD until agreed acceptance gates. No need to chase every microsecond or minute allocation in isolation, but quantify and classify unresolved evidence; never hide failures or relax gates without rationale.

## 6. Tooling and portability

Required capabilities on any new development environment: authenticated GitHub read repo/PR/commit/diffs; write authorized development branch; inspect Actions run/job logs and artifacts; Windows runner with verified GStreamer SDK and frozen candidate DLLs; local compilation and testing where available; web research of official docs/upstream source; read private diagnostics locally without publishing them.

Account-specific connector sessions and credentials do not transfer through this document. The owner must authorize the new environment with least necessary access; do not copy tokens, passwords or RTSP credentials into prompts. Check capability using read-only retrieval first; validate authorized branch/CI workflow and log access before resuming. Do not modify production or grant broad permissions merely for migration. Retain original GitHub repo rather than rebuilding it; backup all relevant branches and essential Actions artifacts/logs before expiry. This file contains public technical summary only; private chat exports and host files stay separate.

## 7. Suggested initial instruction for successor

Read this file, ACTIVE_HANDOFF, latest actual PR HEAD, recent exact job logs and relevant full history. Confirm frozen vs current state and report verified findings, failed or missing evidence and tool access. Do not resume code development until explicitly authorized. On resumption prioritize actual external-stop qualification and continuous production integration; retain existing requirements, avoid repeated host tests. Preserve evidence and update handoff.

Official references: https://gstreamer.freedesktop.org/documentation/applib/gstappsrc.html ; https://gstreamer.freedesktop.org/documentation/multifile/splitmuxsink.html ; https://docs.gtk.org/gio/class.Cancellable.html ; https://docs.github.com/en/actions/how-tos/manage-workflow-runs/download-workflow-artifacts .
