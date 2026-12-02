# 詳細インターフェース・GUI・異常処理仕様 v1.1 (review draft)
Source baseline c3c25800, last strict worker43fdfd5d. Existing contracts below are source observations, not new production behavior. Target contracts marked PROPOSED.

## Existing integration boundary
| Component | Actual source observation | Required preservation |
|---|---|---|
| RecordGUIWorker.ps1 | Mandatory SessionId parsed as GUID, normalized N; %LOCALAPPDATA%/C545D_GStreamer/Control/session_<id>.stop and .ready | session-scoped start/stop; no stale/other session signal accepted |
| Record.ps1 | optional -StopFile; Test-C545DStopRequested checks leaf; managed unexpected exit code0 also recovers, not interpreted as user stop | stop authorization separate from process exit status |
| CommonSettings.ps1 | %LOCALAPPDATA%/C545D_GStreamer/settings.json and camera_password.dpapi; existing Read-C545DSettings/Read-C545DPassword | retain configuration and DPAPI user binding; never print values |
| SegmentNamer.ps1 | existing temp names recognized, final yyyy-MM-dd_HH-mm_HH-mm.mp4 with numbered suffix on collision | finalize only qualified closed file, never overwrite old completed files |
| SegmentNamerWorker.ps1 | FileSystemWatcher and pending/retry maps | bound future retention, preserve independent lifecycle; verify exact parameters and shutdown |
| Observer | START_WEEKLY_OBSERVER.cmd, EXPORT_WEEKLY_REPORT.cmd, STOP_WEEKLY_OBSERVER.cmd for qualified v0.4.2 | independent recorder operation, retain history/cadence |
Source files at frozen baseline; hashes RecordGUIWorker b26cf788a55002086b851a5f4b1e8989b0c13860, CommonSettings aa83f8a2cdd39c05aac19f50357b47111a37bcd2, SegmentNamer bb8eda64a4d6874b4a9fa1ea8ff076264a27e666, SegmentNamerWorker d87f90e75a1d8d825b164d8665e75763e26f5816. No private settings contents needed.

## GUI contract (preserve existing visual layout, no new GUI redesign)
PROPOSED state semantics: Idle, Starting/Qualifying, Recording, Stopping/Draining, Recovering, Stopped, Failed. Existing controls/labels and settings behavior must first be inventoried from launcher source and existing GUI tests; names here are logical states, not verified literal UI labels.
- Start creates one new owned session; reject duplicate starts. Read existing settings, validate availability without leaking secret or writing to recording destination unnecessarily. Readiness is not proof of active recording; display confirmed status only.
- Stop applies only to owned session; latch and acknowledge without blocking UI; keep status Stopping until verified EOS and file close/worker/namer outcome. If stop before qualification, label cancelled, not finalized. Stop timeout/failed EOS shown as incomplete; never display success merely on process exit.
- During retry, show recoverable fault and waiting state; stop persists across generations. Explicit Start after verified exit uses new session. Preserve prior paths and configuration.
- Closing GUI, disk full, startup failure, config missing, forced OS shutdown: inspect existing behavior, review target policy before changing. Never auto-kill unrelated processes. No claim that abrupt power loss is lossless.
- Proposed status channel carries session ID, generation, typed phase, reason, media-finalization status, last closed segment ID, counters, missing evidence; do not log credentials, paths or media. Existing interface compatibility takes priority; implementation format/version TBD.

## Failure disposition matrix (target)
| Event | Required action | Resume policy | Evidence |
|---|---|---|---|
| User stop before qualification | discard only unqualified data, release owned graph | no | cancelled/no valid MP4 |
| User stop after qualification | freeze live admission, transfer accepted startup, EOS all tracks, verify close and cleanup | no | G3, actual request |
| Transport error/disconnect | stop new admission, preserve qualified data, drain and seal | only safe seal + new trusted clock + no stop | G4 |
| One-track stall / persistent FULL | distinguish source vs downstream; bounded EOS attempt | not automatically until classified/qualified | track mask, queue/time |
| Clock backward/conflict/domain trust loss | refuse invalid input, preserve accepted media, safe seal | no automatic trust assumption | source evidence |
| Output error/disk full/permission | report incomplete, preserve existing files, avoid overwrite, bounded cleanup | proposed fail closed until resolved | actual error and artifact state |
| Invalid/foreign/stale bus or fragment | refuse as evidence of success; no unsafe advance | no | owner/generation/IDs |
| EOS timeout/drain no progress | report failed/incomplete; bounded recovery policy | no unverified restart | queue ownership + error |
| Observer failure/quota | preserve recorder, flag diagnostic gap | recorder continues | G7 |
| SDK/ABI/hash mismatch | refuse candidate install/start; preserved prior version | only qualified package | G0/G8 |
- CI watchdog3s FULL/5s admission no-progress and retry250ms..4s are candidates; do not freeze as production thresholds without test/approval. Distinguish known faults from hypotheses. Do not trim valid frames or synthesize silence to equalize endpoints.
- Resource control: never hold session lock during blocking graph operations; no unbounded status/event lists. Count accepted, sent, pending, EOS and closed separately; all transitions validated by exact generation. No publication until file integrity verified. See DESIGN, ACCEPTANCE.
