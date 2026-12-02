# C545D 基本設計・詳細設計 v1.0 — target proposal
Existing production is unchanged; strict worker is CI-only. Reuse verified modules, do not simply remove hosted guard from a test executable. Read SPEC for requirements and EVIDENCE for observed results.

## Architecture
```mermaid
flowchart TD
 GUI[Existing GUI / launcher] --> S[Session supervisor / stop latch]
 S --> I[RTSP input / common-clock qualification]
 I --> L[Wide video decode]
 I --> R[Tele video decode]
 I --> A[Stream1 audio decode]
 L --> Q[Bounded qualified admission / startup drain]
 R --> Q
 A --> Q
 Q --> V[15fps videorate / compositor]
 Q --> AU[48k mono AAC]
 V --> X[x264 medium QP24]
 X --> M[splitmuxsink MP4]
 AU --> M
 M --> F[Closed segments / naming]
 M --> B[Owned bus / fragment gate]
 B --> S
 O[Detached read-only observer] -. metrics .-> S
 O -. closed metadata .-> F
 O --> Z[Local sanitized report ZIP]
```
Stock Record.ps1 blob e56f96730180e0ba0db8e80e4427228bb5005b69: TCP rtspsrc, latency750, drop-on-latency, ntp-sync, tcp-timestamp. These are baseline facts, not capture-clock truth. Strict CI maps qualified reference times into one epoch. RTP clocks per SSRC; establish RTCP SR/common clock trust, reject missing/conflicting/backward evidence, preserve true phase. See docs/SYNC_ARCHITECTURE_COMPARISON.md; proxy comparison is not real recorder evidence.

## Components / contracts
- Record.ps1, RecordGUIWorker.ps1, existing SegmentNamer and launcher: preserve interfaces and behavior; inspect actual arguments, credentials and config before integrating. No invented replacement API.
- tests/c545d_native_sr_latch_recovery_ci.c: hosted-only strict worker, finite150s/three generations, synthetic inputs; extract/reuse qualified components behind production controller with test-only fixtures separate.
- tests/c545d_reference_retime_model_ci.h and c545d_native_retime_admission_ci.h: successful enqueue commits mapping/admission once; FULL retains unadmitted pending, reject leaves clock unchanged. Startup rows qualified once then transferred. Compressed ring and raw pending are separate layers.
- tests/c545d_native_start_drain_ci.h and c545d_native_drain_eos_ci.h: exhaust qualified batch under limits, freeze new admissions, actual all-track EOS; graph NULL and no retained references. No destructive flush of valid data to pass.
- native/recorder/c545d_epoch_gate.h: generation, active/draining/sealed/failed, 64-bit counts, EOS mask, operator stop precedence. Resume only sealed transport fault, higher generation. Caller serializes and owns actual graph/buffers.
- native/recorder/c545d_fragment_gate.h: synchronous finalization, sequential ID, exact private epoch path, bounded storage. Fixture %010d is not production naming. Check on-disk file independently.
- native/recorder/c545d_bus_gate.h: typed fields and exact pipeline/mux source pointers, generation, output EOS after all fragments closed; fail closed on invalid/error.
- native/recorder/c545d_retry_policy.h: monotonic optional budgets, bounded exponential delays; CI250ms..4s, 90s/64 attempts. Production no artificial outage/attempt cap proposed; retain cancellable I/O and actual RTSP/clock qualification. TCP probe is not clock readiness.
- native/recorder/c545d_track_progress.h: each admitted track monitored, intentional EOS excluded. CI5s inactivity or >3s FULL (not final production values). Repeated pixels with advancing count not detected. Don't auto-recover an unclassified stall.
- tests/c545d_native_tail_observer_ci.h: fixed8 rows/tap, 64-bit ordinals. Independent readback tests/c545d_native_short_content_ci.c, c545d_native_strict_id_audit_ci.py and c545d_native_multi_id_audit_ci.py.

## Session state machine (target)
```mermaid
stateDiagram-v2
 [*] --> Starting
 Starting --> Qualifying
 Qualifying --> Recording: trusted clock and qualified startup
 Starting --> Stopped: cancel
 Qualifying --> Stopped: cancel before activation
 Recording --> Recording: verified rollover
 Recording --> Draining: stop or fault
 Draining --> Sealed: all EOS / close / empty / NULL
 Draining --> Failed: error or timeout
 Sealed --> RetryWait: recoverable transport, no stop
 RetryWait --> Starting: new generation
 RetryWait --> Stopped: stop
 Sealed --> Stopped: operator stop
 Sealed --> Failed: domain or stall
```
Latch stop across session generations. Serialize resume and stop with same lock; observe stop also before graph construction, during qualification/admission, drain and retry. Never hold lock across blocking graph calls. Prequalification cancel reports no validated MP4. After activation freeze live input, preserve qualified batch/admitted data, all-track EOS, drain owned output bus, verify fragment identities/paths, graph NULL and empty ownership; timeout is incomplete, not pass. Sealed transport may retry; stop forbids retry. Current --operator-stop-final is private test interface, not GUI integration. Current stop readiness is coverage criterion, not production requirement.

## Buffering, timestamps, media
Video appsrc candidate8 each/16MiB each, audio64/256KiB, input appsink8 in fixture; bound buffer count AND bytes, no new unbounded history. Audio 64*40ms at8k mono =40KiB payload, not total memory bound. Preserve x264 settings; do not switch zerolatency to solve backpressure. FULL attempts not losses. AAC priming ~1024 samples/21.333ms, encoder reset distinct from mux rollover; no unconditional per-file trim. Known compositor terminal short-pad extension/black-side rows at EOS; retain valid frames, report coverage, not fake alignment. Fault-tail duration difference not matching-content sync offset. Hourly normal split; 4s accelerated only. Compare mux offsets/durations to independently decoded local intervals, not blindly sum durations.

## Packaging/diagnostics
Frozen same-build GLib/GIO candidate, official GStreamer 1.28.8 SDK reference and ABI gates; select exact pair/provenance before production. Versioned separate folder, SHA256, preserve old installation and history, rollback only normal stop. Detached observer read-only, closed-file metadata, bounded CSV/JSON/ZIP, no secret/media uploads; independent release. See OPERATIONS and SPEC.

References: https://gstreamer.freedesktop.org/documentation/additional/design/synchronisation.html ; https://gstreamer.freedesktop.org/documentation/applib/gstappsrc.html ; https://gstreamer.freedesktop.org/documentation/multifile/splitmuxsink.html ; https://gstreamer.freedesktop.org/documentation/x264/index.html ; https://www.rfc-editor.org/rfc/rfc3550.html .
