# Dependency version status — 2026-12-03 JST

Policy: newest compatible stable release is the release target, not permission for live installation. Keep frozen 1.28.8 patched comparison unchanged. No host update approved.

| Dependency | Current known baseline | Latest verified upstream | Official reference | Status |
|---|---|---|---|---|
| GStreamer / bundled plugins | 1.28.8 / videorate 1.28.8.1 (Windows actual CI) | 1.28.9, 2026-11-06; MSVC x64 installer 2026-11-19 | https://gstreamer.freedesktop.org/releases/ ; https://gstreamer.freedesktop.org/data/pkg/windows/1.28.9/msvc/ | Stock A/B PASS 680 trials (run 47089487216); patched ABI and full graph qualification pending |
| GLib/GIO/GObject | stock 1.28.8 and 1.28.9 both 2.82.4; all six core DLL hashes differ; patched baseline unchanged | 2.90.2, 2026-11-25 | https://download.gnome.org/sources/glib/2.90/ | Source/ABI and patch applicability review pending; no independent DLL substitution |
| FFmpeg/libav | avcodec 61.19.100 / avformat 61.7.100 / avutil 59.39.100 in both stock SDKs; product revisions differ | FFmpeg 9.1, 2026-11-20 | https://ffmpeg.org/download.html | Do not assume bundled avdec_h264 uses latest standalone FFmpeg; verify ABI/codec and Windows 10 compatibility |
| Python | CI runner Python 3.12.10 (both stock jobs) | 3.15.2 as listed at official Windows release page | https://www.python.org/downloads/windows/ | CI tools separate from deployed recorder; compatible version review pending |
| PowerShell | deployed source baseline 5.1; stock CI pwsh 7.6.10 | LTS 7.6.6 per Microsoft lifecycle page | https://learn.microsoft.com/powershell/scripting/install/powershell-support-lifecycle | Windows PowerShell 5.1 and pwsh 7 are separate compatibility targets |
| Node.js | stock CI v22.23.5 | 26.14.0 LTS (2026-11-30) | https://nodejs.org/ja/blog/release/v26.14.0 | CI only, compatibility pending |
| .NET | actual target/runtime inventory pending | 11.0.0 STS / 10.0.15 LTS | https://dotnet.microsoft.com/en-us/platform/support/policy | Windows 10 target compatibility pending |
| OpenSSL | stock SDKs both 3.5.0; actual loaded module/use pending | 4.1.1 / 3.5.10 LTS (2026-12-01) | https://openssl-library.org/source/ | ABI and support branch check; do not mix major versions |
| zlib | frozen z-1.dll hash known, runtime version pending | 1.4 (2026-11-04) | https://www.zlib.net/ | MSVC library filename changes; no direct DLL substitution |
| x264, AAC, intl, MSVC, Actions and remaining transitive dependencies | actual version inventory incomplete | Not yet verified | official upstream sources to identify | OPEN, do not claim latest |

The official 1.28.8 and 1.28.9 videorate.c blobs both d0c1dcfa5a904d568d4063c1f893aa2b2541a2e0 (previous live source check). 1.28.9 includes RTP security follow-up and RTSP/depay fixes; replay may still differ due to other modules. Stock jobs download official installer plus vendor SHA256 sidecar and compare, record hashes of SDK bin DLLs and selected actual plugin paths/versions. Sidecar fetched from same official host, not independently pinned or signature verified. Existing frozen reference not overwritten. Stock comparison only, no patched GLib/GIO, no host, no full recorder/CPU/memory/ABI qualification. On any changed golden result inspect evidence; no automatic adoption. Future: daily official version check and dependency registry, full isolated patched candidate regression, explicit adoption decision.

## Verified stock Windows SDK A/B

[Run 47089487216](https://github.com/taku077/c545d-recorder/actions/runs/47089487216) passed both jobs. Full 146-bin-DLL inventory per version is recorded in STOCK_SDK_1288_1289_DLL_INVENTORY.json. 143 hashes changed, three identical. Six frozen reference DLL hashes all differ; no reuse approval. Actual runner PowerShell 7.6.10 is newer than the prior upstream lookup value; latest-support table must be rechecked, not treated as authoritative. x264 stock file version 0.164.14. zlib/intl resource version absent. New read-only dual static ABI scan is pending; dynamic/CRT/Windows10/media/resource tests still required. Official stock SDKs are not the patched candidate.

## Upstream-first reconciliation (2026-12-03)
See [UPSTREAM_FIX_RECONCILIATION.md](UPSTREAM_FIX_RECONCILIATION.md). Official stable and post-release development fixes must be reviewed independently; existing DLL compatibility is only a comparison control, not adoption approval. New upstream videorate series directly overlaps T07; GLib latest source retains relevant core patterns, pending per-patch and runtime review.
