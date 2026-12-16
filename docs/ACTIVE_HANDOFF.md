# C545D — ACTIVE DEVELOPMENT HANDOFF (FINAL PRODUCT)

**現行安定運用版と次期開発PRを分離する。次期開発は下記の限定承認範囲のみ。**

- **Exact branch HEAD:** `release/final-core-gio-20261203` / `e491eb85d82051357a531beda0eb27d0df43b305`
- **Verified snapshot source:** [HANDOFF_CURRENT.md](https://github.com/taku077/c545d-recorder/blob/e491eb85d82051357a531beda0eb27d0df43b305/docs/HANDOFF_CURRENT.md)
- Separate next-development PR: [PR #62](https://github.com/taku077/c545d-recorder/pull/62)

## Recent final-product CI (newest first; exact tested SHA)

A documentation-only HEAD can differ from the tested SHA. Do not treat an older successful run as current approval; compare intervening changes.

| Tested SHA | Outcome | Run |
|---|---|---|
| 478d72a51beb53abe0892cc965649ca07e235f92 | success | [#47163015642](https://github.com/taku077/c545d-recorder/actions/runs/47163015642) (attempt 1) |
| 3ac9aaefbaa10f6f206b69aa9850cc4d6d81ccd8 | failure | [#47156108746](https://github.com/taku077/c545d-recorder/actions/runs/47156108746) (attempt 1) |
| 18ab6baf0c850e217787ec6b2352f70fd1879af6 | success | [#47151514527](https://github.com/taku077/c545d-recorder/actions/runs/47151514527) (attempt 1) |
| 31a7e3df11207ecd4b0fa9d32737518b20804a86 | success | [#47142310015](https://github.com/taku077/c545d-recorder/actions/runs/47142310015) (attempt 1) |
| ff18ac6382bb14c59a1f67939f79b4b32fcb7be9 | failure | [#47140872720](https://github.com/taku077/c545d-recorder/actions/runs/47140872720) (attempt 1) |
| 65939389daa82eec2c0c021cc5b7da10aa25af16 | failure | [#47139811565](https://github.com/taku077/c545d-recorder/actions/runs/47139811565) (attempt 1) |

## Latest run details

- Artifact 15754983297: C545D-1289-core-gio-verified; 865290 bytes; expired=False; expires=2027-03-03T17:29:44Z; digest=sha256:c851ae89e408d68303846eec3226b7cec1eaaa9bf5ad445edf166ffb2141d105

## Current final-product checkpoint

### FINAL SCOPE 2026-12-04 JST — 1.28.9 core GIO candidate CI PASS, exact ZIP retrieved and checked
- User requested practical latest stable recording with core leak fix. [Run 47163015642/job 144455431588](https://github.com/taku077/c545d-recorder/actions/runs/47163015642/job/144455431588) SUCCESS at tested SHA 478d72a51beb53abe0892cc965649ca07e235f92. Actual static scan 428 PE modules/73 GIO importers/1753 named imports, exports 2047/2047, zero unresolved/mismatched/new direct DLL dependency names. Both off and on exact package Unicode+space path GUI start, dual RTSP, worker ready, expected runtime/GIO module, normal Stop/EOS, H264/AAC decode, Quit and stock unchanged PASS. 64 cycles each of four controlled official/candidate registry/no-change arms: Key effect 20932 -> 2; PrivateUsage effect 91590656 -> 1671168 B (98.18% reduction); absolute candidate handles gate <=4 passed. These are control-adjusted camera-free CI effects, not actual host long-run result.
- Exact artifact [15754983297](https://github.com/taku077/c545d-recorder/actions/runs/47163015642/artifacts/15754983297) C545D-1289-core-gio-verified, 865290 bytes, expiry 2027-03-03T17:29:44Z, digest sha256:c851ae89e408d68303846eec3226b7cec1eaaa9bf5ad445edf166ffb2141d105. Downloaded outer ZIP; SHA256 matched GitHub digest and CRC passed. Extracted inner C545D_Recorder_1289_CoreGIO.zip 866351 bytes; CRC PASS; SHA256 4C349A8C5BD96AD7553C35B08E6CFBE375C308781176674AD986725BA08D03CC matches CI. Contains unchanged RC35 EXE and private GIO overlay; requires official 1.28.9 MSVC x64 installed; fingerprint mismatch falls back to stock (not repaired). First use copies matching runtime locally; no separate CMD, no installed DLL override, preserve previous installation. Delivered as CI-qualified candidate, not actual host qualification, not public release or merge. No user diagnostic request; no additional experiments. Actual Tapo/Win10 long-duration resource and physical sync unverified. No need to rerun already-passing CI unless new material evidence. Scope complete at CI candidate delivery; stop further development absent explicit new request. Automatic entry point now final branch, main refresh run 47163667694 SUCCESS; verify live branch and new auto-refresh snapshot when resuming.
- **Actual owner PC report 2026-12-04 04:13 JST:** after updating GStreamer to 1.28.9 and starting the new recorder EXE, owner reports 1-hour segmentation, recording, stop and restart all PASS. Version command output previously confirmed 1.28.9; standalone invocation showed plugin scanner/dependency warnings without the recorder's PATH setup. Do not infer these warnings persist in the recorder or require reinstallation. This is direct owner functional confirmation, not independent file/decode or loaded-module verification. Actual patched GIO selection and uninterrupted long-term PrivateUsage/Key-handle trends remain unconfirmed; ordinary recording can succeed via stock fallback. No repeat functional tests, no interruption of current recording, no new user diagnostic requests or speculative changes. Preserve running setup and rollback. Historical allocator-retention evidence: [64-minute synthetic hour qualification](https://github.com/taku077/c545d-recorder/actions/runs/46246742545/job/141295544723) PASS, late 32min PrivateUsage -604 KiB, private commit -608 KiB, handles223→221, both parts decoded; [256-cycle capacity/heap comparison](https://github.com/taku077/c545d-recorder/actions/runs/46160229588/job/141025726053) late adjusted allocated +418 B, committed +233472 B, handles -1. Supports finite normal allocation/retention hypothesis, not proof of zero leaks or identical final product. No further leak research absent new evidence and explicit request.
- **Owner follow-up 2026-12-04 JST: patched GIO identity PASS on the actual recording PC.** Owner ran the read-only Get-Process gst-launch-1.0 / Modules / Get-FileHash SHA256 check and reports exact SHA256 `662FFD54C128D5BA226DD9048AF1C390BA27141C69754936A9D6DCF598CC5455`, matching the qualified GIO binary referenced by the live process. This supersedes the earlier unconfirmed GIO selection status above. Disk file identity at the loaded module path, not an independent dump of mapped memory; no additional check needed for ordinary acceptance. Owner-confirmed recording/hour split/stop/restart PASS retained. Remaining product acceptance is uninterrupted long-run resource stability (P5); use existing noninvasive observation and previously qualified evidence, no restart, no repeat leak investigation, no expansion into experimental P2/P3 or release without explicit scope/approval. P6 release decision remains separate.

## Resume rules (fail closed)

Read the live final branch HEAD, exact source, newest CI attempt, failed jobs/logs and artifact availability before work. No experimental PR restart, extra user diagnostics, merge, deployment or scope expansion without explicit authorization. Hosted CI is not real Win10/Tapo verification. Do not infer successful recording from handoff refresh. Older sections remain at the exact source link.

## Separate next-generation development (not deployed)

- [PR #62](https://github.com/taku077/c545d-recorder/pull/62) — `investigate/c545d-status-only-monitor-20261120` / `92b5d6a143e33842b449097926d5f3b846f0e28d`
- [Exact next-development checkpoint](https://github.com/taku077/c545d-recorder/blob/92b5d6a143e33842b449097926d5f3b846f0e28d/docs/HANDOFF_CURRENT.md)
- Tested SHA `fba62af981aae55b01a34a678de643d28f42999f`: success, [#49644103246](https://github.com/taku077/c545d-recorder/actions/runs/49644103246) attempt 1
- Older branch runs not exhaustively listed; use exact run links and paginate if needed.

### 2026-12-16 JST — P2-F 分割前後の両試験 4/4 PASS（限定）、元の厳格7/9はFAIL継続
- PR #62 基点84c0398a → [実装 fba62af981aae55b01a34a678de643d28f42999f](https://github.com/taku077/c545d-recorder/commit/fba62af981aae55b01a34a678de643d28f42999f)。文書込みHEADは refs/pull/62/head を取得。既存 Windows [49644103214/job152898676545](https://github.com/taku077/c545d-recorder/actions/runs/49644103214/job/152898676545) graph SUCCESS、他2 skipped、成果物0（期限なし）。1回限定の仮説1/1完了、残0。再実行不要。既存の合成RTSPと terminal-after-split を再利用し、録画実装・停止時点・4秒設定は変更なし。
- 分割前7/9は各1本で安全停止し、厳格判定は split coverage のみ拒否。自然分割後7/9は各2本、音声186/186・188/188、映像左右各113/113・114/114、音声と映像それぞれの実測境界欠落・重複0ns。全6本のハッシュ不変。全フレーム同一性は未証明。反復は合成器出力で既に最終IDに集中。
- P2-F新方式は検証済み。正式な旧判定の置換は未承認。次は既存の結果を正式採用するか判断し、同一試験は繰り返さない。A/H未完、B/C限定PASS、D矛盾復旧BLOCKED、E一時的不足のみPASS・全体FAIL、G未完。P3保留・release HOLD。
- 新規CIは対象1回＋共通監査変更で自動起動した[ガード付き比較49644103246](https://github.com/taku077/c545d-recorder/actions/runs/49644103246/job/152898833734)1回。後者もcoverageとgraph SUCCESS、7/8/9のaudio/video/audit各rc0、成果物0。別条件のため対象試験には加算しない。
