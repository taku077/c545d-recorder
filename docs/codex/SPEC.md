# C545D 要求仕様書 v1.0 — owner review draft
Baseline: 2026-12-02 JST, frozen code 43fdfd5d, pre-transfer HEAD022af0b6. MUST = existing owner requirement/agreed policy; PROPOSED = new candidate, not approved; TBD = needs decision. Release HOLD.

## R1 — Objective
MUST: Windows 10, Tapo C545D, unattended continuous 24/7/365 recording. Eliminate time-dependent unbounded growth of CPU, PrivateUsage and handles; preserve video/audio quality, temporal correspondence, file integrity and continuity. No routine forced restart as root fix. No claim of proved infinite stability.

## R2 — Media contract
MUST: stream1 wide left, stream6 tele right, one 2560x720 15fps MP4, x264 medium QP24, mono AAC 48kHz target192kbps from stream1. avdec_h264 preferred. Retain existing high-quality AAC selection, no silent fallback to voaacenc. Hourly 3600s segmentation, not 1GB split; existing naming, GUI, start/stop/restart behavior retained. Verify actual GOP-aligned duration tolerance against established contract (TBD final tolerance). Do not change media settings without evidence and owner approval.

MUST (owner clarification 2026-12-05 JST): Audio is the highest-priority recorded content. Preserve its quality, timing, continuity and all received/qualified audio; prevent avoidable recorder-induced audio loss and prioritize safe audio recovery. Video preservation is secondary evidence during an audio fault, not a substitute for audio continuity or a normal-recording PASS. Existing synchronization, integrity, no fabricated media, stop/recovery safety and approval requirements remain. Specific fault recovery policy and thresholds still require evidence and review.

## R3 — Synchronization
MUST: preserve physical left/right and audio timing, not just equal file PTS. Separate source clock, receiver PTS, mapped epoch, file-local time and physical exposure. Do not independently zero tracks or conceal faults with arbitrary trim, silence or stale repeats. Report missing matches and uncertainty. PROPOSED synthetic comparator: known paired source-clock skew <=66.666667ms (one frame); report coverage, phase and drift independently. Physical L/R, A/V and drift acceptance thresholds TBD; no proof from synthetic pairs alone.

## R4 — Lifecycle and integrity
MUST: explicit stop from every session phase, cancel unqualified startup and retry, no unintended restart; protect admitted data through EOS and finalize MP4, confirm graph/resource release. If no qualified data, report cancellation/no valid MP4. If EOS or file verification fails, report incomplete and preserve evidence; no fabricated success. Explicit later restart supported.
MUST: safe recovery after transport interruption with prior epoch finalized, new trusted clock, no stop latch. Distinguish domain/stall/output fault from transport. PROPOSED: no automatic recovery for unclassified/domain/stall/output errors until safety shown; bounded progress watchdog, no artificial finite recording or retry count in actual production. Detailed timeouts/backoff TBD after integrated qualification.

## R5 — Resource and diagnostic quality
MUST: finite buffering/ownership, fixed-size monitoring, no accumulating media history. Measure PrivateUsage, working set, CPU normalized clearly, handles, threads, queue levels and missing samples. Distinguish committed bytes from allocated live blocks; no zero-leak claim from a short plateau. PROPOSED warmed slopes, peak and post-cleanup comparisons with matched baseline; final numeric budgets/durations TBD after evidence/owner review.
MUST: separate read-only observer, 60-second samples, initial report 72h then 7-day intervals, one-click exceptional export. UTC/JST, PID/start identity, CPU delta, private/working set, handles/threads, process/restart boundaries, observer overhead and missing data. Closed MP4 metadata only, no heavy decoding per tick. Local CSV/JSON and ZIP manifest, metrics, integrity, events and summary. No automatic upload, private camera data, routine WPR/ETW, injection, registry modification, privilege escalation, recorder restart or stop by observer.
MUST: agreed nominal logical storage 458.14MiB for compliant files (200MiB CSV +256MiB report/workspace +2MiB journal +128KiB receipts +12KiB state); max45 daily CSV and32 ZIP. Only conservative reported-window pruning; preserve completed ZIPs/unreported/unknown evidence. Capacity exhaustion may prevent diagnostic writes, not recording. Key details disabled until qualified. History and cadence preserved. See existing operational checklist and parallel diagnostics policy.

## R6 — Distribution, UX, support
MUST: versioned side-by-side Windows package, exact source/SDK/runtime/ABI and SHA256 manifest, separate observer identity, preserve credentials/config and recordings, safe normal stop and rollback. No live DLL swap, forced handle closing or unauthorized registry changes. Separate recorder and observer release gates; tiny classified residual need not delay limited release if agreed safety gates pass. No production change without approval; no release merely to meet date.
MUST: AI reuses existing evidence, isolated tests, Windows CI, consolidated host-only acceptance after automatic gates; minimal user work.

## Open decisions
D1 final physical sync/A/V/drift thresholds and truth method; D2 warmed CPU/private/handle budgets and duration; D3 automatic recovery taxonomy, retry and watchdog timeouts; D4 disk-full/output failure behavior and segment tolerance; D5 packaging/UX details and exact selected DLL candidate. These are proposals for review, not permission for the agent to invent values. No wholesale rewrite, new cloud recorder, GUI redesign or new collection without a specific authorized scope.
