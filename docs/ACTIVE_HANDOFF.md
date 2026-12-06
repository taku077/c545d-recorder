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

- [PR #62](https://github.com/taku077/c545d-recorder/pull/62) — `investigate/c545d-status-only-monitor-20261120` / `ad50c07f1692dc26563847ed35b6b60f04f3906e`
- [Exact next-development checkpoint](https://github.com/taku077/c545d-recorder/blob/ad50c07f1692dc26563847ed35b6b60f04f3906e/docs/HANDOFF_CURRENT.md)
- Tested SHA `ec5e0e20ec704336e9d448a505a5213fdf1184c7`: success, [#47693983918](https://github.com/taku077/c545d-recorder/actions/runs/47693983918) attempt 1
- Tested SHA `9709b5dcf11bb6314d394d327a3ac374bf78dafa`: failure, [#47692975565](https://github.com/taku077/c545d-recorder/actions/runs/47692975565) attempt 1
- Tested SHA `6979f6307730d496e7f849b505d1743fa378052a`: failure, [#47690144028](https://github.com/taku077/c545d-recorder/actions/runs/47690144028) attempt 1
- Tested SHA `c539637ba5f543f49b6aca44010f17000111f1fa`: failure, [#47671635730](https://github.com/taku077/c545d-recorder/actions/runs/47671635730) attempt 1
- Older branch runs not exhaustively listed; use exact run links and paginate if needed.

### 2026-12-07 JST — P2 latest CI pending; actual earlier short-content error quantified
- Latest ec5e0e20ec704336e9d448a505a5213fdf1184c7 guarded 47693983918 coverage job146222638345 SUCCESS, graph146222696975 in_progress; compatibility 47693983917/job146222638216 and recovery 47693983895/job146222638543 in_progress on repeated job queries. No new actual media verdict; no additional dispatch or code change.
- Earlier actual recovery [47692975551/job146219454451](https://github.com/taku077/c545d-recorder/actions/runs/47692975551/job/146219454451) CONTENT_PAIR_ERROR quantified: first short marker LR16.455100ms, LA37.779198ms, RA21.324098ms PASS; second LR-30.677600ms, LA38.974665ms, RA69.652265ms >66.666667ms gate by2.985598ms. Output left/right markers both ordinal31 and PTS2066666667ns, audio PTS2101166666ns; source offsets L4583289866/R4613967466/A4578815200ns, audio marker ordinal52. The RA residual is the difference between source right/audio marker offsets and decoded offsets, not a measured audio gap or MP4 edit rounding; cannot infer cause from one marker or blame source, network, or manifest changes. Source probe logs synthetic content markers, workflow measures pair differences independently. GStreamer official rtspsrc/rtpjitterbuffer docs distinguish NTP/reference timestamps, playout and buffering; no settings change justified. Keep exact 66.666667ms gate. Inspect currently running recovery before any further action, not repeat unchanged merely for favorable result. P2 original7/guarded9 and ordinary matched additional<=100ms unresolved; P3 and product integration deferred per owner. No stable/host/release/Codex/65min changes.
