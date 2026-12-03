# C545D — ACTIVE DEVELOPMENT HANDOFF (FINAL PRODUCT)

**最終製品用ブランチが正本。実験PR #62 は履歴であり再開対象ではない。**

- **Exact branch HEAD:** `release/final-core-gio-20261203` / `dcf288f3a97f3a7148ae7477b9445b8422c8a31c`
- **Verified snapshot source:** [HANDOFF_CURRENT.md](https://github.com/taku077/c545d-recorder/blob/dcf288f3a97f3a7148ae7477b9445b8422c8a31c/docs/HANDOFF_CURRENT.md)
- Historical experiment: [PR #62](https://github.com/taku077/c545d-recorder/pull/62)

## Recent final-product CI (newest first; exact tested SHA)

A documentation-only HEAD can differ from the tested SHA. Do not treat an older successful run as current approval; compare intervening changes.

| Tested SHA | Outcome | Run |
|---|---|---|
| 478d72a51beb53abe0892cc965649ca07e235f92 | in_progress | [#47163015642](https://github.com/taku077/c545d-recorder/actions/runs/47163015642) (attempt 1) |
| 3ac9aaefbaa10f6f206b69aa9850cc4d6d81ccd8 | failure | [#47156108746](https://github.com/taku077/c545d-recorder/actions/runs/47156108746) (attempt 1) |
| 18ab6baf0c850e217787ec6b2352f70fd1879af6 | success | [#47151514527](https://github.com/taku077/c545d-recorder/actions/runs/47151514527) (attempt 1) |
| 31a7e3df11207ecd4b0fa9d32737518b20804a86 | success | [#47142310015](https://github.com/taku077/c545d-recorder/actions/runs/47142310015) (attempt 1) |
| ff18ac6382bb14c59a1f67939f79b4b32fcb7be9 | failure | [#47140872720](https://github.com/taku077/c545d-recorder/actions/runs/47140872720) (attempt 1) |
| 65939389daa82eec2c0c021cc5b7da10aa25af16 | failure | [#47139811565](https://github.com/taku077/c545d-recorder/actions/runs/47139811565) (attempt 1) |

## Latest run details

- No artifacts returned for newest run at snapshot time.

## Current final-product checkpoint

### FINAL SCOPE 2026-12-04 JST — explicit owner request for latest stable GStreamer with core leak fix
- Owner explicitly reopened ONLY latest stable compatibility and practical recording with the memory/Key handle repair. Do not resume PR62 P2/P3/T07, new features, new architecture, Codex, host diagnostics, repeated user trials, public release or merge. Existing RC35 working installation must remain intact. Latest stable official GStreamer 1.28.9 (2026-11-06), https://gstreamer.freedesktop.org/releases/ and https://gstreamer.freedesktop.org/news/ verified. Six stock core DLL hashes differ from 1.28.8 despite GLib/GIO version 2.82.4; use exact measured stock inventory CI 47089487216; never blindly copy old DLL to installed SDK.
- Previous exact final HEAD 3ac9aaefbaa10f6f206b69aa9850cc4d6d81ccd8 run 47156108746 job 144430454338 FAIL: off/fallback arm full GUI start, dual RTSP, stop EOS, independent decode, quit and stock unchanged PASS; on arm dual RTSP started but WRONG_RECORDER_RUNTIME, launch1/error0/mp4=1. Corrected runtime was not observed; cause of fallback not proven. Prior run 47151514527 artifact 15750940599 is old 1.28.8 successful fixture, not latest or host qualification.
- Exact new workflow commit 478d72a51beb53abe0892cc965649ca07e235f92 read back, blob d800c40a5fbd37b49fae1c9bfb116224f2de0af1. On final branch only, retains pinned RC35 release, same rebuilt core-only GIO SHA256 662FFD54C128D5BA226DD9048AF1C390BA27141C69754936A9D6DCF598CC5455, official pinned 1.28.9 installer and six stock hashes, static exported name/ordinal/import and dependency symbol checks before load. No experimental recording graph changes. Version-specific local runtime copy, matching PATH before recorder inspection, remove additional registry-prime step introduced in failed prior attempt (hypothesis, not root cause proved). Preserve Unicode+space exact GUI smoke, off/on runtime and loaded GIO checks, EOS, decode and quit; add reuse of existing 64-cycle official/candidate no-change/registry resource gates on disposable runner. Release archive only after all gates pass. No host approval or long-run physical sync proof.
- New CI https://github.com/taku077/c545d-recorder/actions/runs/47163015642 in_progress at lookup. Intended artifact C545D-1289-core-gio-verified / C545D_Recorder_1289_CoreGIO.zip, NOT yet generated or deliverable. Read exact run completion/logs and artifact before any delivery. Do not report pending CI as success, do not ask owner for new measurement or deploy unverified binary. No background completion promise. If failed, classify specific gate, do not blindly rerun or expand scope.

## Resume rules (fail closed)

Read the live final branch HEAD, exact source, newest CI attempt, failed jobs/logs and artifact availability before work. No experimental PR restart, extra user diagnostics, merge, deployment or scope expansion without explicit authorization. Hosted CI is not real Win10/Tapo verification. Do not infer successful recording from handoff refresh. Older sections remain at the exact source link.
