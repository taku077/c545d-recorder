# C545D recorder — agent operating contract

## 2026-12-16 JST — ユーザー承認: 有限の合格基準・試行管理（P2）
- [P2_EXIT_CRITERIA.md](docs/codex/P2_EXIT_CRITERIA.md) をP2の必須終了判定・優先順位・停止条件として適用。既存厳格ゲート/100ms目標は維持。仮説は原則3試行まで（より厳しい既存上限優先）、同じ未解決項目で2仮説が判断を進めなければCI/診断を止めレビュー。条件後付け・無変更再試行禁止。P2-D/Eの受信/保全と時刻資格の分離を優先し、比較条件を固定する。P2全体の合格・実機適用・リリースは別。現行安定版/SDK/ホストを変更しない。

## 2026-12-09 JST — 最新のユーザー決定（優先適用）
- 現行安定版は現在トラブルなしとのユーザー報告。継続使用し、現行版の不具合が発生した場合は現行版として個別対応する。GStreamerの更新等を契機に必要性・変更内容・互換性を確認して更新を検討する。自動更新・実機介入の承認ではない。
- 次期版は製品化を急がない。未解決技術課題の解消を最優先とし、製品統合・GUI/命名・配布・リリース等の製品化優先を停止する。既存の成果・検証結果は保持する。未解決技術課題の解決に直接必要な変更のみ例外とする。
- 現在のP2では従来Phase 7の厳格な未達（持続音声途絶時の分割境界・保全）と引き継ぎ拒否時の追加音声欠落（360ms、目標100ms以下）を優先。安全条件・証拠性を維持し、上流実装と既存実測を再利用して根本原因を追う。未達を合格に読み替えず、無根拠な再試験や異常放置で分割を成立させない。P3以降はP2の残課題を整理後に従来の承認範囲で扱う。新規機能、実機診断、マージ、公開、Codex移管はこの決定によって許可されない。


Status: owner accepted hybrid development; current phase P2. Explicit owner authorization is required for each new phase or implementation scope. Release HOLD. No production/host changes.

## Start here
- For an explicitly authorized Codex Goal session, read [docs/CODEX_TASK.md](docs/CODEX_TASK.md) first. The owner approved keeping detailed task instructions in GitHub and sending only a short goal referencing that file (2026-12-16). The current live handoff and existing P2 exit criteria remain controlling; this is not broader Codex authorization.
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
