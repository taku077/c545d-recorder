# C545D recorder — agent operating contract

## 2026-12-16 JST — 次期版の再開に必要な無人継続条件（所有者指示）
- 所有者は、年単位の開発でも毎回の「進めて」入力や新規チャットへの手動移動が不要で、実用的な無人継続が可能なら許容できると明示した。一方、現状の仕組みでは不要と判断し「出来る仕組みが思いついてからにして、じゃないと1年は無理」と指示。次期版の追加開発は引き続き保留。短い定期実行を長時間連続稼働と混同しない。
- 再開の前提は、現在のChatGPTを利用し、Codexを前提にせず、ユーザーの反復操作なしでGitHubの最新状態取得・必要な開発判断・修正・CI・引き継ぎ・再開を実用的に継続できる仕組みと、その権限、利用上限、費用、実行頻度、停止条件の確認。単なる案や未検証の機能を成立済みと扱わない。ユーザーの承認前に実装・実験・定期タスク・追加課金を開始しない。新しい見通しと所有者の明示判断が必要。現行安定版は従来どおり別扱い。

## 2026-12-16 JST — 次期版の追加開発保留（所有者判断）
- 所有者は「1年規模はさすがにいらない」と回答。年単位の次期版開発は承認されていないため、PR62の追加実装・調査・実験・CIを保留。新しい実現可能性・工数評価と所有者の明示判断なしに再開しない。既存資産は保存し、PR閉鎖・削除・永久断念とは扱わない。現行安定版は別の既存運用方針を維持。

## 2026-12-16 JST — 開発着手前の実現可能性評価と所有者の判断（最優先）
- 所有者指示「開発する前に決めてくれる？ 判断は俺がすることだから」。AIの役割は事前評価・根拠・選択肢・推奨の提示。開発するか、継続・中断・断念するか、予算を追加するかは所有者が決める。過去の一般的な継続承認やGoal指示を、新しい評価に基づく承認の代用にしない。
- 新規開発または未解決課題へのまとまった追加開発の前に、①実用上の目的と効果、②現在のAI能力・権限・環境での実現可能性と根拠、③全体の解決経路・主要障害、④合理的な工数/利用枠/CI等の見積りと不確実性、⑤既存技術・現行版継続・保留等の代替案、⑥有限の作業範囲・消費上限・打切条件、⑦推奨（着手/限定調査/保留/断念）を短く示す。完成時期・成功率が推定不能なら明記し、根拠のない数字を作らない。限定したレビューで判断材料が得られるならその範囲のみ提示する。AI能力不足、必要環境不足、原理的制約、未知を区別する。
- 評価をユーザーに提示し、対象・予算・打切条件について明示的な判断を受けるまで、実装・新規実験・CI投入を開始しない。承認済みの有限範囲では毎回の小作業ごとの承認は不要。見積りが崩れた、同じ根本課題を細分化し続ける、上限到達、新たな重大障害などの場合は一旦作業を止め、評価を更新し所有者の判断を受ける。既存の安全停止条件、品質基準、承認境界はそのまま適用する。
- 進捗は当初の主要課題の解消と実用効果で評価し、コミット・小試験・局所PASS数で完成見通しを水増ししない。解決経路が見えない場合は「現在の能力と条件では合理的なコストで解決できると判断できない」と明記する。作業を進めること自体を成果にしない。現行安定版の運用判断と次期版開発判断は区別する。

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
