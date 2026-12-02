# 環境構築・運用・リリース手順 v1.0 (計画、実機作業未承認)

## 1. Codex Cloud の試行
- OpenAI公式: https://help.openai.com/ja-jp/articles/20001545-using-codex-cloud ; 利用枠: https://help.openai.com/ja-jp/articles/11369540-using-codex-with-your-chatgpt-plan
- Web/desktop でクラウド環境を作成・公開し、既存の taku077/c545d-recorder を接続する。ローカル実行や self-hosted runner を録画PCに設定しない。必要な権限のみ付与し、トークンをプロンプト・ソース・ログに書かない。
- 対象は PR62 の investigate/c545d-status-only-monitor-20261120。main は索引用であり開発対象ではない。新規 task の checkout と実 HEAD を照合する。PR62 の base も別調査ブランチなので、移行のみを理由に main へマージしない。
- AGENTS.md, docs/codex/PLAN.md, EVIDENCE.md を入口にする。次の phase に必要な資料のみ読む。環境の setup は再利用可能な Linux の最小ツール（Git、Python3、C compiler 等）とする。既存 repo の依存・実行コマンドを調べてから設定。実際に利用できるツールを確認し、不明なバージョンやコマンドを決めつけない。
- P0 read-only check: git checkout/HEAD、PR、Windows CI の run/job/log、artifact metadata、ローカルクラウドの compiler/python、依存取得と公式文書参照の可否。ネットワークは正規設定/許可範囲内。書き込み・workflow実行権限は別の明示許可で確認する。ツールによる拒否は理由と影響を報告し、再経路で回避しない。Cloud環境の実際の能力は未確認。
- GitHub-hosted Windows runner が Windows ネイティブのビルド・実行場所。Linux の成功を Windows の成功としない。既存workflowの SDK 1.28.8、MSVC、frozen DLL の取得と検証を再利用。参照 docs/CORE_GIO_SDK_1288_REFERENCE.json、docs/CORE_GIO_CANDIDATE_SAFETY_GATE.md。setup で毎回無目的に全ての依存をビルドしない。対象phaseの必要分だけ。
- Cloud task を切り替えると未コミット変更は引き継がれないことがある。重要な変更は承認された Git ブランチに保存、正確な SHA、ログ URL、次の gate を記録。ユーザーの利用枠は設定画面等で確認し、未取得の残枠を断定しない。

## 2. 証拠保存
- EVIDENCE E10 の observer 0.4.2 artifact 15387187001 は 2026-12-07T14:08:17Z (JST 12/7 23:08:17) 期限。先に ZIP を安全な非公開保管場所に保存、outer SHA256とinner SHA256を区別して照合。CI-only、インストール禁止。保存済みと確認できていない。
- 72h original C545D_SAFE_WEEKLY_20261130_085758_38fe5f18.zip は現在の取得で未発見。録画PC/以前保存した原本/エクスポートから既存のものを保全、公開GitHubには入れない。新たな測定を依頼しない。
- 重要な Actions の raw logs / artifacts は保存期間がある。対象runの一覧、期限、SHA、保存場所、取得/検証状態を台帳化し、必要なものから確保。秘密を含むログは公開しない。既存 Git 履歴のバックアップはすべての関係ブランチと親コミットを含める。PRのメタデータと Actions の証拠は Git clone だけでは完全には保存できない。
- ChatGPT のエクスポートは補足資料。プロジェクト指示と現行の判断は本AGENTS/SPEC/PLAN/EVIDENCEに優先的に残し、会話全体を毎回投入しない。

## 3. パッケージと実機作業（承認後のみ）
- G0〜G8 の該当自動ゲート合格後、同一ビルドの DLL/SDK/EXE/source manifest、全ハッシュ、依存/ABI、別フォルダでの実行と rollback を確認。現行録画フォルダと旧observer/履歴は保全。DPAPI等の既存資格情報取扱いを維持。
- 承認された作業時のみ旧GUI normal Stop、MP4確定、worker/namer停止、旧GUI終了、新candidate起動。同時録画プロセス起動、上書き、稼働中DLL交換、通常経路での強制終了は禁止。最初の実1時間分割・音声・左右・同期・EOSを確認。正常停止失敗時は勝手に強制終了せず、証拠保全して別incident。
- Rollback: normal Stop → final MP4/worker/namer exit → preserved old version → recording verified。Observer変更は別系統。実機試験は独立した一回の統合計画にまとめる。
- 既存詳細: docs/C545D_INITIAL_RC_OPERATIONAL_CHECKLIST_20261124.md、docs/C545D_CONSOLIDATED_WIN10_ACCEPTANCE_PLAN.md、docs/C545D_RECORDER_DIAGNOSTICS_RC_GATEBOARD_20261124.md。

## 4. 独立診断ツール
- v0.4.2 limited scope CI qualification済み、未公開/未導入。72h 初回以降7日、60秒サンプル、異常時 one-click、ローカル ZIP のみ。仕様・容量は SPEC R5。既存の履歴・報告 cadence を保つ。手動WPR/UMDH/重いETWは既定OFF、Key detail OFF。
- Observer update は録画システムを停止させない。旧版0.4.1以前の cooperative stop 非対応に注意。旧 observer を特定できない/エクスポート実行中不明なら移行延期。正常終了確認なしに別 observer を起動しない。詳細: docs/C545D_OBSERVER_ONLY_MIGRATION_CANDIDATE.md。v0.4.2 は自身の STOP_WEEKLY_OBSERVER.cmd と既存 START/EXPORT wrappers を使う設計。単なる wrapper 起動メッセージを起動成功の証拠としない。
- 保存容量不足で診断書き込み/出力が止まっても録画継続。未報告、完成済ZIP、未知/途中ファイルの自動削除なし。必要な保管整理は別途承認。報告の欠落区間を健康と判定しない。
