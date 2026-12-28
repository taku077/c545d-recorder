# C545D — 他のAIを含む引き継ぎの入口

更新: 2026-12-28 JST（現行安定版更新候補の進捗追記）。最初にこのページと [AGENTS.md](../AGENTS.md) を読む。**次期版 PR #62 は開発保留。現行安定運用版の音声問題は未解決。** 引き継ぎは開発再開の承認ではない。

## 最短で現状を確認する
1. [ACTIVE_HANDOFF.md](ACTIVE_HANDOFF.md) ／ [ACTIVE_HANDOFF_CONFIG.json](ACTIVE_HANDOFF_CONFIG.json) を読み、ライブの各ブランチ/PR HEADに照合する。自動生成先は既存のまま。資料とライブに差があればライブを優先。
2. 該当する以下の系統だけを読む。古い main の HANDOFF_CURRENT.md、過去のPR、長大な履歴を最初から全部読む必要はない。
3. 正確な実行SHA、CI結果・失敗ログ・artifactを確認し、所有者に次に必要な判断を提示。未承認の変更・CI・実機操作は禁止。使用中のAIサービスの権限が不足する場合は報告し、公開資料だけで可能な作業に限定する。

## A. 現行安定運用版（実機で使用されていた版）
- ブランチ [release/final-core-gio-20261203](https://github.com/taku077/c545d-recorder/tree/release/final-core-gio-20261203)。12/21確認HEAD `081670c3f142283292f276b7cb86e0e0451fb3c9`、[詳細チェックポイント](https://github.com/taku077/c545d-recorder/blob/081670c3f142283292f276b7cb86e0e0451fb3c9/docs/HANDOFF_CURRENT.md)（冒頭の FINAL SCOPE を読む）。
- 実テストSHA `478d72a51beb53abe0892cc965649ca07e235f92`、[Windows CI 47163015642](https://github.com/taku077/c545d-recorder/actions/runs/47163015642/job/144455431588) 合格。12/21に実ログと差分を確認：GUI/dual RTSP/Stop EOS/MP4 decode/Quit/stock unchanged off/on PASS、64 cycle A/B Key effect 20932→2、PrivateUsage 91,590,656→1,671,168 B。以後HEADとの差はHANDOFF_CURRENT.mdのみ。直前の[失敗 47156108746](https://github.com/taku077/c545d-recorder/actions/runs/47156108746/job/144430454338) WRONG_RECORDER_RUNTIME は修正済み。実機の完全な長期安定性や音声保持を証明しない。
- [成果物15754983297](https://github.com/taku077/c545d-recorder/actions/runs/47163015642/artifacts/15754983297) C545D-1289-core-gio-verified / 865290 bytes / outer SHA256 c851ae89e408d68303846eec3226b7cec1eaaa9bf5ad445edf166ffb2141d105 / expiry 2027-03-03T17:29:44Z。12/21メタデータで未期限切れ。過去の取得・CRC・ハッシュ照合は詳細文書参照。今回再ダウンロードはしていない。使う時は再取得し照合。内ZIP C545D_Recorder_1289_CoreGIO.zip SHA256 4C349A8C5BD96AD7553C35B08E6CFBE375C308781176674AD986725BA08D03CC。
- 12/04所有者報告：1.28.9 MSVC + 専用GIO runtimeで録画/1h分割/停止/再開合格、実プロセスのGIOモジュールパス上ファイルのSHA256一致。最新の連続稼働状態は未確認。P5長期安定性未確定、P6公開判断は別。
- 12/18以降、所有者は映像に明らかな飛びが見えない一方、音声が雑音混じりで途切れると報告。OBS GStreamer Sourceによる比較では持続的なジー・バリバリ音が現行録画ツールよりひどいと報告。OBS動作確認は原因の特定ではなく、カメラマイク劣化・カメラ符号化/RTSP経路・受信処理・再生などの切分けは未完。GIO修正が直接DSP/音声処理を変更した証拠はないが、間接影響も排除できず、根因は未確定。既存のCIは音声サンプル保持の完全比較ではない。既存の源泉監査は詳細文書の12/18項参照。
- OBS用MinGWと現行MSVCの同一フォルダー混在が一時発生、再導入後に主要DLLの存在/不在を確認し分離。現行ツールの別の専用runtimeからgst-launchが稼働していたことは報告済み。公式MSVC再導入後の実機録画・全DLL/依存/環境/音声への無影響は独立再検証していない。OBSは専用プロセス環境で起動してSourceが認識された。運用構成は秘密情報を除き必要時に所有者の許可を得て確認。録画停止・再インストール・DLL置換を要求しない。
- **12/28 現行系 1.28.10 MSVC x64 [公開済み](https://github.com/taku077/c545d-recorder/releases/tag/c545d-stable-12810-mp4)**。公開ZIP再取得とSHA256・CRC確認済み。[配布記録とビルド元](https://github.com/taku077/c545d-recorder/blob/e1607b9801b1f1022d92ea884cf8c248b0fad270/docs/RELEASE_12810_MP4.md)／[検証と引き継ぎ](https://github.com/taku077/c545d-recorder/blob/release/candidate-gstreamer-12810-20261213/docs/STABLE_12810_QUALIFICATION.md)。単独復号の先頭20msに関する元CIの失敗と独立対照結果を区別する。実機適用・実音声改善は未確認。旧1.28.9はロールバック用、OBSとPR62は変更なし。

## B. 次期版（開発保留、製品未適用）
- [PR #62](https://github.com/taku077/c545d-recorder/pull/62) draft/open。ブランチ `investigate/c545d-status-only-monitor-20261120`、12/21確認HEAD `31a6db5b44f05a9abe730578064e0e587ecb178a`。
- 対象HEADの [AGENTS.md](https://github.com/taku077/c545d-recorder/blob/31a6db5b44f05a9abe730578064e0e587ecb178a/AGENTS.md)、[P2終了基準](https://github.com/taku077/c545d-recorder/blob/31a6db5b44f05a9abe730578064e0e587ecb178a/docs/codex/P2_EXIT_CRITERIA.md)、[PLAN](https://github.com/taku077/c545d-recorder/blob/31a6db5b44f05a9abe730578064e0e587ecb178a/docs/codex/PLAN.md)、[EVIDENCE](https://github.com/taku077/c545d-recorder/blob/31a6db5b44f05a9abe730578064e0e587ecb178a/docs/codex/EVIDENCE.md)、[HANDOFF_CURRENT冒頭](https://github.com/taku077/c545d-recorder/blob/31a6db5b44f05a9abe730578064e0e587ecb178a/docs/HANDOFF_CURRENT.md) を必要な範囲だけ読む。
- [旧成功 49644103246](https://github.com/taku077/c545d-recorder/actions/runs/49644103246) テストSHA fba62af981aae55b01a34a678de643d28f42999f、coverage/graph成功。ただし現在HEADとの差分に試験コード等が含まれるため現在の全体合格ではない。artifact 0。
- **最新の重要な未達（12/21実ログ確認）**： [Linux 49786429584](https://github.com/taku077/c545d-recorder/actions/runs/49786429584/job/153382572970) SHA da113b8746d8bdb6dc787ea47716f06354a7c522 FAIL、11条件中2条件で右映像マーカー読取不能（5件受入時）、誤受入局所改善3/3→0/3は全体合格ではない。artifact 0、試行残0。 [Windows 49763702802](https://github.com/taku077/c545d-recorder/actions/runs/49763702802/job/153304691198) 実行SHAの短縮形 2c94bcd7、FINAL_WINDOW pass=0/post_packet=0、reserved=0で注入前FAIL、2 job skipped、artifact 0、試行残0。無変更再試験禁止。
- P2正式PASSはFのみ、B/C限定PASS、A/D/E/G/H未完（E一時不足限定PASS・全体FAIL、D/G停止条件あり）。追加音声欠落100ms以下の全体達成未証明、240/400/440ms事例、G根因未確定、P3/release HOLD。P1既存合格は再利用。詳細は最新EVIDENCEとHANDOFF冒頭。
- 12/16所有者は年単位の反復操作を伴う開発を拒否。無人継続の実用的な仕組みと権限・費用・利用上限・再開/停止条件・実現可能性を確認し、所有者が明示判断するまで追加実装・実験・CIは保留。12/21の他AIへの資料整備依頼は引き継ぎのみで、再開・永久断念・PR閉鎖・新規実験・課金の承認ではない。次期版の再開にあたっては最新所有者判断を確認する。

## AI引き継ぎの方法
- このページとAGENTS.mdを入口にする。認可済みなら所有者の非公開リポジトリのAGENTS.md/最新HANDOFF_CURRENT.mdも読む。公開情報で足りるときは非公開へアクセスしない。
- GitHubを単一の管理先とし、別ドライブへの同じ資料の二重管理は不要。生録画・生ETL・実設定等は必要時のみ別途所有者承認の上で扱う。アクセス権限を勝手に変更しない。
- 最新の要求のみ実施。過去のモデル/サービス固有の操作案は現在の利用可能性を保証しない。以前の利用方針は非公開DECISIONSおよび対象PRのAGENTSに保存。別AIへの資料引き継ぎ自体は依頼済み、開発承認とは区別。
- mainの自動更新は3時間ごと・指定CI終了・手動・設定変更で両系統を取得する既存設計。自動集約の成功を録画合格と混同しない。最新失敗が別workflowにある場合は個別runを読む。
