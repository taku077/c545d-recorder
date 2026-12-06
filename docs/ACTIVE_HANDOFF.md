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

- [PR #62](https://github.com/taku077/c545d-recorder/pull/62) — `investigate/c545d-status-only-monitor-20261120` / `e47a41d00c4f890278998c38229b050091531e3b`
- [Exact next-development checkpoint](https://github.com/taku077/c545d-recorder/blob/e47a41d00c4f890278998c38229b050091531e3b/docs/HANDOFF_CURRENT.md)
- Tested SHA `c6685c7eb3afa6727bf24f2024f6aca11672a2f9`: failure, [#47670700457](https://github.com/taku077/c545d-recorder/actions/runs/47670700457) attempt 1
- Older branch runs not exhaustively listed; use exact run links and paginate if needed.

### 2026-12-07 JST — exact per-track diagnostic selftests PASS on Windows and Linux
- Actual Windows [47670700422/job146148874689](https://github.com/taku077/c545d-recorder/actions/runs/47670700422/job/146148874689) SUCCESS, graph skipped as intended. Linux coverage [47670700457/job146148874778](https://github.com/taku077/c545d-recorder/actions/runs/47670700457/job/146148874778) SUCCESS. Both actual logs C545D_TRACK_CONTINUITY_SELFTEST_PASS,positive=2,negative=11,publication=0 and existing cross-fragment, timing, fault-tail, rejected-evidence selftests PASS. Tested SHA `c6685c7eb3afa6727bf24f2024f6aca11672a2f9`. Model controls, no new actual MP4 proof. Shared audit path additionally triggered existing guarded split regression [47670700457](https://github.com/taku077/c545d-recorder/actions/runs/47670700457), guarded graph job146148962740 in_progress at lookup, not a deliberate new recording or 65min run; inspect actual result, do not repeat blindly. No change to strict aggregate gate, manifest/reopen, release or stable product. P2 OPEN (priority additional120ms>100ms), original Phase7 FAIL, P3 NOT QUALIFIED. Next check real candidate diagnostic in the existing guarded regression if exercised; otherwise distinguish untested real-media evidence. Review coherent manifest/reopen replacement only after evidence. No new CI dispatch in this documentation commit.
