# Codex Goal 実行指示 — PR #62 / 2026-12-16 JST

## 使用方法・適用範囲
所有者承認済みの方式: 長い詳細指示はこのファイルに置き、Codex の目標設定欄には短い参照付き目標だけを送る。先に詳細指示をチャット送信する必要はない。目標設定の公式上限は4,000文字。Goal/Persistentの実際の挙動は利用環境と選択モデルに従う。利用枠節約を優先し、Persistentや高速実行を無断で有効化しない。これは一時的なCodex作業の入口であり、恒久移管や新規開発範囲の承認ではない。
対象は公開リポジトリ taku077/c545d-recorder の次期版 PR #62 のみ。現行安定版は維持。P2の承認済み残課題以外に進まない。現行のユーザー指示がこの入口文書と異なる場合は最新の明示指示を優先する。

## 開始時の必須確認
1. main の docs/ACTIVE_HANDOFF.md、docs/ACTIVE_HANDOFF_CONFIG.json、docs/HANDOFF_READ_FIRST.md を確認し、実際のPR #62のHEADと比較。作業ブランチ investigate/c545d-status-only-monitor-20261120 を使う。mainの自動資料が古ければライブHEADを優先。
2. ライブHEADの AGENTS.md、docs/codex/P2_EXIT_CRITERIA.md、docs/codex/PLAN.md と docs/codex/EVIDENCE.md の最新ブロック、docs/HANDOFF_CURRENT.md の最新ブロックを読む。長い履歴は必要な箇所だけ検索し、全体を毎回投入しない。最新の実CI・対象SHA・実ログ・失敗・成果物を必要範囲で照合。文書HEADの成功を実行合格と混同しない。
3. 既存の試行上限・使用済み回数・停止済み系列を確認。アクセスできない場合は不足情報を明示し、古い前提で実装しない。

## 今回の技術目標
P2の未達ゲートを根本原因の修正と独立実行証拠で解消する。終了は P2_EXIT_CRITERIA.md の必須条件すべてPASS、または既存停止条件に基づく根拠付きBLOCKED/INCOMPLETEの報告。単なるCI成功で終了しない。
2026-12-16時点の参照基点 eaa18ec7f071868d4fc31b25a9e408bb52ca225b は文書HEAD。開始時に最新状態へ読み替える。
- 現時点の次の具体的課題はP2-Cの部分受入（1～5件）後の保全設計。初回0件用の終了処理を流用せず、空トラック・不正受入・既存媒体欠落を避ける。直前の初回投入前SR再照合修正 bbb3bfccd4ea5d8f24fa025e72ef1d6187141745 はLinux抽出試験のみ。Windows統合は次の影響範囲の試験で独立識別できる場合に同梱する。
- A未完、B/C限定PASS、D FAIL/矛盾中BLOCKED、E一時不足のみPASS・全体FAIL、F正式PASS（旧判定FAILの履歴維持）、G未完、H最終回帰未実施。D/E/Gの停止済み系列を新証拠なしに再開しない。具体的な次作業はライブ引継ぎを優先。
- 追加音声欠落<=100msは各必須復旧条件で維持。240ms/8 slots/5ms SR整合性等の既存ゲート、独立MP4読出し、所有権、証拠保全を維持。歴史的240/400/440msと同一条件の比較なしに改善を断定しない。資格回復不能なら安全拒否を優先し、未達を記録する。P2-Fを再試験する必要はない（依存性に影響がある場合の最終回帰は別）。

## 効率・試行・停止
- 既存実装、上流公式ソース、過去の実測を再利用し、仮説・反証条件・合格条件を先に固定。根本原因に最短の方法を選ぶ。小さい抽出比較を優先し、必要なWindows実グラフ検証へ進む。全体CIや受動診断を理由なく反復しない。
- 同一仮説は原則3試行まで、より厳しい既存上限優先。同一項目で2仮説が判断を進めない場合は追加CI/診断停止・レビュー。新証拠のない再実行、条件後付け、未検証の合格扱いは禁止。利用枠不足や必要権限・根拠不足時は安全に停止し、正確な引継ぎを残す。
- 既存の正常運用版、ユーザーPC、SDK、カメラ設定、録画仕様、品質基準を変更しない。P3移行、製品化、公開、マージ、実機診断の再要求、新規機能、課金、無断の実行環境変更を禁止。公開側に秘密や生診断情報を書かない。既存の承認・権限境界を尊重する。

## 終了時
変更ファイル・実装SHA・実際のCI/ローカル実測・失敗/未実施・試行消費・成果物/期限・次の作業・停止理由を日本語で簡潔に記録。materialな進捗は既存 HANDOFF_CURRENT / EVIDENCE / PLAN へ反映し、再取得して確認。自動引継ぎを維持。P2未完でも事実どおり報告し、P3/releaseはHOLD。ユーザーの追加操作を求めない。

## 入口整備時に確認した証拠（新規試験ではない）
- main のACTIVE_HANDOFFの次期版HEADは92b5d6a1で遅延、ライブPRは上記eaa18ec7。push/PRの当該文書SHAのrunは0。
- 既存 Windows run 49644103214: graph SUCCESS、他2 skipped、artifact0。比較49644103246: coverage/guarded graph SUCCESS、artifact0。Fの既存証拠を再利用。最新CはLinux抽出比較でありWindows合格ではない。
- この入口整備は文書のみ。録画コード・CI・合格判定・開発段階を変更しない。

公式: https://learn.chatgpt.com/docs/developer-commands?surface=app ; https://developers.openai.com/cookbook/examples/codex/using_goals_in_codex ; https://developers.openai.com/cookbook/examples/codex/iterating-development-workflows-with-codex
