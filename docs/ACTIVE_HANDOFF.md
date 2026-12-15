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

- [PR #62](https://github.com/taku077/c545d-recorder/pull/62) — `investigate/c545d-status-only-monitor-20261120` / `fba62af981aae55b01a34a678de643d28f42999f`
- [Exact next-development checkpoint](https://github.com/taku077/c545d-recorder/blob/fba62af981aae55b01a34a678de643d28f42999f/docs/HANDOFF_CURRENT.md)
- Tested SHA `fba62af981aae55b01a34a678de643d28f42999f`: success, [#49644103246](https://github.com/taku077/c545d-recorder/actions/runs/49644103246) attempt 1
- Older branch runs not exhaustively listed; use exact run links and paginate if needed.

### 2026-12-16 JST — P2-F 映像終端の根拠を修正、厳格 Phase 7/9 は FAIL のまま
- PR #62 基点 c3cb3f76e90630901643be70a2453860bcf15478、実装 [611fced5](https://github.com/taku077/c545d-recorder/commit/611fced5d6a092c7511299924cb8e60efec9a3f3)。文書込み最新 HEAD は refs/pull/62/head を取得。変更は tests/c545d_fault_tail_live_audit_ci.py とそのセルフテスト。録画経路・試験注入・既存合否条件に変更なし。
- 映像 duration 不明時に公称 15fps から 1/15 秒を補っていた。4秒境界の直前フレームの長さだけ不明でも連続候補 True → missing video frame duration で拒否。実測フィールドが競合しても拒否。正常対照 True → True、±1 tick は前後とも拒否。Linux 合成 H.264 とモデル音声による監査検証のみ。新規 Windows CI 0、録画・実機・物理同期の改善は未測定。詳細は docs/codex/EVIDENCE.md 冒頭。
- A/H INCOMPLETE（最終影響回帰 NOT_RUN）、B/C 限定 PASS、D FAIL・同一源矛盾からの即時復旧 BLOCKED、E 一時的観測不足のみ PASS・全体 FAIL、F FAIL、G INCOMPLETE。P2 継続、P3 保留、release HOLD。
- 次は F1 分割前の迅速停止と F2 自然な4秒分割後の障害を両方必須とする案の承認判断。承認後のみ下記の条件で既存 fixture を分け、独立読出し・全受入ID・実測した両トラック境界・再オープンとハッシュを照合。旧判定は保持。未承認で注入を動かさない。
