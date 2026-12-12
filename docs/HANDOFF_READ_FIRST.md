# C545D — 新規チャット開始時に最初に読むファイル

**2026-12-13 最新のユーザー指示（従来の次期開発継続承認に優先）：次期版PR #62は一時停止。現行安定運用版のGStreamer 1.28.10への安全な更新だけを優先する。** 次期版停止時HEADは `5b001735dc40dce07e46df5ee800ffff42fe4842`。次期版コード・CI・マージを再開しない。稼働中の1.28.9安定版ブランチは維持し、更新候補は [release/candidate-gstreamer-12810-20261213](https://github.com/taku077/c545d-recorder/tree/release/candidate-gstreamer-12810-20261213) の [HANDOFF_CURRENT.md](https://github.com/taku077/c545d-recorder/blob/release/candidate-gstreamer-12810-20261213/docs/HANDOFF_CURRENT.md) を必ず先に確認。自動生成ACTIVE_HANDOFFの安定版基準は変更せず、未検証候補と混同しない。公式Windows MSVC x64配布・SHA256未確認が現在のブロッカー。公式配布確認後、既存GIOリーク修正との互換性・実録画回帰・ロールバックを検証し、合格した実在成果物のみ提供する。ユーザーの稼働環境への未検証変更は禁止。

**[ACTIVE_HANDOFF.md](ACTIVE_HANDOFF.md) → [CONFIG](ACTIVE_HANDOFF_CONFIG.json) → 両系統のライブHEADと実際のCIを照合。**

2026-12-04、ユーザーがP1〜P6の残項目を現行版と分離して再開することを明示承認した。現行安定運用版は [release/final-core-gio-20261203](https://github.com/taku077/c545d-recorder/tree/release/final-core-gio-20261203)。1.28.9・修正版GIOの実機適用と録画・分割・停止・再開は確認済み。P5の長期安定性は通常録画のまま観察、追加診断要求・停止・再インストール不要。次期開発は [PR #62](https://github.com/taku077/c545d-recorder/pull/62) のみ。現行版の実機合格を次期版へ流用しない。次期版の適用・マージ・公開は別承認。無断のCodex移管、無制限CI反復、新機能追加、既に解決したリーク原因調査の再開は禁止。

**AI利用方針（2026-12-05、優先適用）：** GPTチャットを開発の基本とし、Codexは利用枠の制約からユーザーが明示的に希望した限定作業だけに使用する。毎回モデル・推論レベル・速度を指定し、原則GPT-6.2 Sol / Medium / Standard、単純作業はLow、難題は根拠に応じHigh、Astraは必要時のみLow/Medium。最高設定の常用、無断の移管・課金・Work提案は禁止。公式仕様の変化を確認し、使用可能なモデルから費用対効果を優先する。開発継続・終了はユーザーが決める。詳細はPR62のAGENTS.mdとdocs/codex/CODEX_START.md。

各チャットでは両系統を混同せず、該当HEADの docs/HANDOFF_CURRENT.md と検証済みSHA、最新失敗ログ、成果物・期限を読む。P1既存合格を再利用し、次期P2 T07の残課題に限定する。正常な音声映像の分割差と音声途絶後の欠落を区別し、既存厳格ゲート・証拠保全を維持する。実際の録画コード変更・検証結果は該当ブランチの引き継ぎに記録、再取得確認する。文書のみのHEADと実テストSHAを区別する。

信頼済みmainの自動更新は両系統を別々に取得。3時間ごと、指定CI終了、手動実行、設定変更で更新。自動更新成功は録画合格を意味しない。自動更新が遅れている場合は必ずライブHEAD・CIを優先する。
