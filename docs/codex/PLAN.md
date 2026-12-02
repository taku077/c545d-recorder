# 実行計画 / milestone plan v1.0
Development paused pending owner approval. One phase per task. Do not start next phase automatically. Release HOLD. Read AGENTS.md, EVIDENCE and selected gate docs; exact HEAD first. User's trial of Codex is separate from a production deployment decision.

| Phase | Scope and deliverable | Completion evidence / exit |
|---|---|---|
| P0 | Cloud capability and evidence preservation (read-only first): confirm correct PR HEAD, repo source, actual Actions logs/artifact access, dependency availability, no local recorder PC use; preserve expiring E10 and real report privately if available | capability checklist, current usage observed if available, exact source links, backup verification or explicit missing artifact; no code changes |
| P1 | External stop qualification: read existing worker/stop code, workflow and tests; design authorized synthetic test matrix for G3 and verify actual explicit request; no change to production | actual Windows external-stop evidence by phase, admitted ownership, EOS, readback, no unintended resume; if blocked report exact action and stop. Do not silently substitute finite EOS |
| P2 | Continuous production architecture: extract/reuse qualified components behind session-wide stop; preserve media/clock/ownership; isolate fixtures, long-run counter and bounded progress/retry, Windows stall branch | reviewable code/tests, G1/G3/G4 regressions, bounded cancellation across lifecycle, no artificial session limits in candidate; no production install |
| P3 | Strict continuous recording + hour qualification: establish unified synthetic source/A/V and independent oracle, actual 3600s split with new integrated worker, resources and recurrence; combine long tests where possible | G2/G5/G6 evidence, not just 4s split; known limitations and proposed budgets reviewed |
| P4 | Production integration/packaging: exact selected GLib/GIO candidate SDK/ABI/hash; preserve existing launcher/GUI/stop/namer, settings and safe update, observer separate | G0/G1/G3/G4/G7/G8 on exact package, manifest/rollback; no automatic merge/install |
| P5 | Owner-authorized integrated real Windows10 acceptance, initial 72h then 7-day diagnostic cadence; one automated session, existing baseline reused | G9 actual real-camera/audio/time/resource/MP4 evidence; no repeated manual investigations |
| P6 | release decision and operation | G10 owner approval, known limitations/versions/hashes, rollback, next observation plan; no calendar-forced release |

P0 includes one read-only capability report; further test authorization separate. P1 may be blocked: retain HOLD and seek legitimate permission/support; do not use another route to evade a denial. P2/P3/P4 can be reordered only if a dependency rationale and changed scope are recorded. No tiny memory-cohort investigation unless new material evidence; separate diagnosis track from release track.

## Cost and iteration control
- Short AGENTS loaded persistently, EVIDENCE/PLAN first; targeted reads only. Do not ingest entire archive or all 942+ changed files by default.
- Each phase: objective, non-goals, exact allowed paths, commands, baseline, acceptance gates and proposed attempt/time/usage budget. User may approve a scope/budget; no estimate masquerades as actual allowance. Prefer cheap deterministic tests before CI, parallel independent checks where justified, batch related fixes. No broad speculative refactor, no repeated full CI when only docs changed.
- For a reproducible failure, capture first failing gate and relevant lines; fix underlying cause and rerun minimal affected test, then targeted regression. Suggested default: after two failed materially different attempts without new evidence, stop/report and propose next experiment rather than looping. New evidence/clear fix can justify a new approved phase.
- At phase exit record exact commit or uncommitted diff, tests/log URLs, numbers, failures, remaining risks, next phase and authorization. Save material progress in source control with approval; separate workspace may not retain uncommitted files.
- No new work on recorder until owner explicitly authorizes; avoid user-PC tasks, merging main, deployment, token/credential copying or restriction evasion.

## Current phase
P0 preparation in ChatGPT: docs-only. Codex trial NOT_RUN. Previous external stop BLOCKED. Last ordinary native CI SUCCESS (E3). Owner requested try Codex before deciding migration; 2026-12-30 remains planning deadline, not release mandate. Next run P0 initial prompt from PROMPTS.md after reviewing docs.
