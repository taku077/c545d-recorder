# C545D recorder — agent operating contract

Status: owner accepted hybrid development; current phase P2. Explicit owner authorization is required for each new phase or implementation scope. Release HOLD. No production/host changes.

## Start here
- Use the active PR #62 branch, not main alone. Compare actual HEAD with docs/ACTIVE_HANDOFF.md on main. Documentation-only HEADs do not imply recorder test success.
- Read docs/codex/PLAN.md for phase and scope; docs/codex/EVIDENCE.md for current baseline. Read SPEC, DESIGN, ACCEPTANCE and OPERATIONS only as relevant to the selected phase. Historical docs/HANDOFF_CURRENT.md (~336k chars) is searchable evidence, not required full-context input.
- If a newer commit or live CI contradicts this baseline, inspect it and update the short evidence ledger. Do not revert to solved investigations.

## Non-negotiable
Preserve Windows 10, wide stream1 left, tele stream6 right, one 2560x720 15fps MP4, x264 medium QP24, AAC mono48kHz target192kbps from stream1, hourly rollover, preferred avdec_h264, synchronization, safe EOS and naming. No change without owner approval and evidence. No forced periodic restart as leak fix. No live DLL swap, forced handle closing, unauthorized registry modification, credential or private host data publication.

## Execution
- Owner workflow (2026-12-05, controlling): ChatGPT/GPT chat is the default for research, implementation, GitHub changes and CI analysis/execution wherever capable. Codex is an occasional, explicitly owner-authorized exception because its usage allowance is constrained; a one-off authorization is not a permanent migration. Every Codex handoff must state a specific available model, reasoning effort and Standard speed, optimizing accepted work per allowance. Start with GPT-6.2 Sol Medium Standard (Low for simple tasks), escalate to High or Astra Low/Medium only for a specific justified hard problem; never default to Astra Extra High, Fast/Ultrafast, fan-out or purchases. Reuse prior work; verify current official model availability and cost guidance. Do not propose Work or automatic transfer. User decides continuation/termination; no blind retries or deployment waiver. No repeat of completed capability/safety trial. Respect safety denials and normal approval paths; never route around a denied operation.
Reuse existing reports, code, source and CI before new tests. Use cloud/hosted Windows runner for Windows tests, not user's recorder. Prefer one focused implementation/verification phase per task, parallel independent checks where justified; do not repeat a failing test without a new hypothesis or fix. Never change pass thresholds to conceal failures. If blocked by permissions or safety check, record exact action, observed error, affected gate and stop that operation; do not bypass. Obtain ordinary authorization for external writes, merge, installation and production actions. No blanket permission implied.
- Preflight: exact branch/HEAD, objective, baseline, allowed scope, available environment and tests.
- Use small reviewable changes, tests plus regression, inspect actual logs rather than CI color only.
- Keep finite fixture and production guarantees distinct. Count missing evidence explicitly; never call inferred physical sync proven.
- For host-only tests first exhaust automatic methods, collect needed metrics in one approved session; do not repeat long manual experiments.
- Report in Japanese: changed files/SHA, tests and measured values, failures, unresolved issues, next step, authorization and release status. Update HANDOFF_CURRENT latest block and EVIDENCE/PLAN for material progress; keep detailed history. Stop after selected phase. No deployment or merge until separately approved.
