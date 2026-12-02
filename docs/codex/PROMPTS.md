# Codex 実行指示（短いプロンプト集）

使用方法: Codex Cloud の既存 repo / active PR branch を選択。最初は P0 のみ。各 phase の実行は所有者の明示指示後。実装・CI 実行・外部書き込みはタスクの承認範囲内に限る。これらは安全性チェックを解除する指示ではない。

## P0 初回: 読み取り専用の環境確認
```text
C545D録画プロジェクトの引継ぎ確認 P0 を実施してください。
AGENTS.md、docs/codex/PLAN.md、EVIDENCE.md、OPERATIONS.md を読んで、
PR62 の実際のHEAD、最新CI、GitHubログ・artifactへのアクセス、クラウド上の
Linux実行環境とWindows CIの利用可能性を確認してください。
main だけで判断せず、録画開発は開始しないでください。
読み取り専用、ユーザーPC操作なし、コード/CI変更なし、push・merge・installなし。
履歴全体の再解析や新規長時間測定は不要です。
利用可能/未確認/不可を区別して、日本語で結果と次のP1の前提を簡潔に報告し、終了。
```

## P1 計画承認用
```text
P1 外部停止検証の計画だけを作成してください。AGENTS、PLAN、EVIDENCE B1、
DESIGN の lifecycle、ACCEPTANCE G3、既存の関連コード/CIのみ参照。
以前の停止モード、未検証の停止段階、既存の検証済み範囲を照合し、
必要最小限のテスト、対象ファイル、期待結果、失敗時の対応、概算の作業範囲を提示。
既存の拒否を回避せず、正規の権限・テスト手段の範囲内で計画すること。
本番変更なし。計画の段階で停止し、承認を待つ。
```

## 各 phase 実装承認後
```text
承認済みの P[n] のみ実施。AGENTS / PLAN / EVIDENCE / 関連 SPEC・DESIGN・
ACCEPTANCE に従い、対象範囲と合格基準を維持してください。
既存成果を再利用し、最小変更→関連単体検証→必要なWindows CI→実ログ解析。
合格基準の緩和、未検証の合格扱い、同一失敗の無目的反復は禁止。
未承認の他phase、main merge、本番deploy、実機操作は禁止。
制約や失敗時は正確な原因と未達ゲートを記録し、拒否を回避しない。
最後に変更ファイル、SHA、実テスト結果、数値、未解決リスク、
次のphaseを日本語で報告。承認範囲の引継ぎ資料を更新し終了。
```

## CI結果レビューのみ
```text
指定run/jobを厳密に確認。対象SHAとruntimeを照合し、実ログの合格・失敗・
欠落をゲートID別に整理。既存証拠との差分だけ報告。CI色だけで判断しない。
新規コード変更、CI再実行、実機作業なし。
```

## 後日の再開
```text
AGENTS、PLAN、EVIDENCE、実PR HEAD、ACTIVE_HANDOFF を照合。
最新の完了phaseと未達ゲートから再開可能な状態を報告。
既に完了した調査のやり直しや自動で次phaseを開始しない。
```

## 参考（公式）
- https://developers.openai.com/cookbook/examples/codex/iterating-development-workflows-with-codex
- https://developers.openai.com/cookbook/articles/codex_exec_plans
- https://developers.openai.com/cookbook/examples/codex/using_goals_in_codex
- https://help.openai.com/en/articles/11369540-using-codex-with-your-chatgpt-plan
利用枠はモデル、タスクの複雑さ、実行場所、コンテキスト等で変わる。資料整備は消費を抑えるための設計であり、節約率の保証ではない。
