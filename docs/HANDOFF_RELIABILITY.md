# Handoff reliability protocol — 2026-12-01

## Authoritative resume sequence

1. Read docs/ACTIVE_HANDOFF.md, then the configured active PR live HEAD, state and base. Never infer active work from main or newest PR number.
2. Fetch the current handoff at the immutable HEAD. If snapshot and live HEAD differ, prefer verified newer evidence; read only the intervening commits and relevant changed paths. Do not scan the entire historical PR every chat.
3. Query GET /repos/taku077/c545d-recorder/actions/runs?head_sha=<SHA> with NO event filter; follow pagination if needed. The specialized commit-workflow connector filters to pull_request and cannot establish absence of push runs. If necessary query the branch for recent runs; match exact SHA, workflow, event, run ID and attempt. Read relevant job steps/logs once. A completed run and a passing acceptance gate are different from a successful recorder test. Documentation-only HEADs need not repeat previous tests: retain exact tested SHA and run/job URL.
4. If a lookup fails or is incomplete, record UNKNOWN/UNAVAILABLE, the endpoint, observed error/status and time (no secrets). Do not infer no run, rate limit, quota exhaustion or failed test from empty results. Check alternate approved read path once. Do not re-run the same expensive test just to obtain visibility.
5. Preserve the last known verified checkpoint, exact source SHA, last successful AND failed technical tests, unresolved blockers, hypotheses, next action, user-action and deployment status. Re-read the final remote file after any write. If automation fails, state that it failed and point to the last verified snapshot plus the newer live PR.
6. On chat transition, reuse the preceding checkpoint and recorded evidence, not stale main or earlier chat summaries. If any source is inaccessible, disclose the gap. No request to repeat completed user measurements.

## Source format and retention

Keep the existing CURRENT_HANDOFF_START marker, configured archive boundary and required protected evidence intact. Newest UPDATE sections first. Keep a compact working checkpoint with current blockers and safety constraints; consolidate superseded updates only after preserving immutable Git links to their complete original contents, run/job IDs and numerical results. Do not truncate protected evidence or remove an unresolved problem. Archive old material by exact SHA; target current section below 18,000 characters, working file below 64 KiB UTF-8. These are operational targets, not permission to delete evidence. Source reader supports raw UTF-8 at exact SHA and a separate 8 MiB defensive ceiling. Never silently replace malformed UTF-8 or publish a stale fallback. Retain historical archive refs; no history rewrite.

## API and CI resource policy

Use exact SHA and known run IDs; avoid repeated polling, full PR history and redundant log downloads. Batch related changes into one commit; run small offline or Linux regression tests before Windows/long-duration tests. Reuse saved artifacts. Prefer event-driven completion and existing scheduled refresh. When exposed, honor Retry-After and X-RateLimit-Reset; for explicit rate limits stop requests until permitted, do not switch credentials to evade limits. If headers are unavailable report that fact, not an assumed quota. No retry loop or duplicate long run; leave unknown status until next permitted checkpoint. Do not create extra scheduled workflows solely to poll.

## Production safety

Active recording development remains PR #62 until deliberately changed in ACTIVE_HANDOFF_CONFIG.json. Handoff-infrastructure PRs do not replace it. Recorder frozen 2dc42121, GIO HOLD; no merge/deploy/restart/host test implied by handoff improvement. Preserve dual-stream, audio, synchronization and hourly MP4 specifications. Real camera qualification is distinct from CI. Never publish RTSP credentials, recordings or raw private diagnostics.

## Incident checkpoint

At active PR #62 HEAD 5dbf0c4bba188def91a7b03ad097c25ba650510f, both push runs previously invisible via PR-only listing succeeded: a68007dd run 46594466283 and bbff9583 run 46598359058 (see exact current handoff). Refresh run 46599975136 completed SUCCESS; previous failures 46594470907 (source decoding) and 46598510556 (missing marker). No evidence of GitHub quota blocking those runs; authenticated quota headers/billing not verified. Next recorder action remains inspect source-adjusted residual outliers and exact SR-generation latency association, qualify controlled larger transition before another hour run. Prior 500us gate unchanged, no user action.
