# Codex向け開発資料 — 最初に読む索引
2026-12-02〜03 JST 準備。録画開発停止中、リリース HOLD。Codexでの試行後にAI移行の最終判断をする。現行PRを維持し、実機には変更を加えない。

| 資料 | 目的 |
|---|---|
| [AGENTS.md](../../AGENTS.md) | 毎回の開発指示・禁止事項・引継ぎ |
| [SPEC.md](SPEC.md) | 要求仕様、録画・診断ツールの既合意条件 |
| [DESIGN.md](DESIGN.md) | 構成図、状態遷移図、再利用部品と処理契約 |
| [ACCEPTANCE.md](ACCEPTANCE.md) | G0〜G10、検証・合格・未検証の区別 |
| [EVIDENCE.md](EVIDENCE.md) | 既存成果と数値、根拠URL、リスク・未解決課題 |
| [PLAN.md](PLAN.md) | P0〜P6、フェーズ完了条件、利用枠節約方針 |
| [OPERATIONS.md](OPERATIONS.md) | Cloud環境、証拠保全、運用、リリース・rollback |
| [PROMPTS.md](PROMPTS.md) | Codexへ貼る短い初回・段階別指示 |
| [CODEX_START.md](CODEX_START.md) | 初回導入手順・モデル・消費枠管理（2026-12-03） |
| [INTERFACES.md](INTERFACES.md) | 既存GUI/設定/命名契約・異常処理表 |
| [TEST_MATRIX.md](TEST_MATRIX.md) | 要求・試験対応表と具体的な停止試験 |
| [DECISIONS.md](DECISIONS.md) | 設計判断・依存ライブラリー台帳 |
| [AI_TRANSFER_START_HERE.md](../AI_TRANSFER_START_HERE.md) | 旧引継ぎ入口、詳細なソースマップ |

読み取り専用のP0から開始。詳細仕様と設計は現行成果をもとにしたレビュー用初版であり、確定仕様と提案/TBDを区別している。受入基準の数値や実装方式の最終承認は今後の課題。従来の設計・データを破棄しない。全文履歴は必要な項目を検索して読む。まず EVIDENCE E10 の期限付き成果物の保全を優先。

現在のコード基準: 43fdfd5dc0c97f8bf49b0590e7eb9c9048faf129。凍結時点のHEAD: 022af0b637032c720731e1eb29bd11b2c0a354bf。文書追加後のHEADはPR62で再取得。最新Windows回帰検証SUCCESSは46892919199/143501537714。外部停止は未検証。すべての設計図は目標構造を示すもので、現在の本番実装を示すものではない。
