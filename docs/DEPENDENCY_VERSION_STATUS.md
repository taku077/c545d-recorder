# Dependency version status — 2026-12-03 JST

Policy: newest compatible stable release is the release target, not permission for live installation. Keep frozen 1.28.8 patched comparison unchanged. No host update approved.

| Dependency | Current known baseline | Latest verified upstream | Official reference | Status |
|---|---|---|---|---|
| GStreamer / bundled plugins | 1.28.8 / videorate 1.28.8.1 (Windows actual CI) | 1.28.9, 2026-11-06; MSVC x64 installer 2026-11-19 | https://gstreamer.freedesktop.org/releases/ ; https://gstreamer.freedesktop.org/data/pkg/windows/1.28.9/msvc/ | Stock A/B queued on development branch; patched ABI and full graph qualification pending |
| GLib/GIO/GObject | patched 2.82.4 lineage; exact frozen SDK references in CORE_GIO_SDK_1288_REFERENCE.json | 2.90.2, 2026-11-25 | https://download.gnome.org/sources/glib/2.90/ | Source/ABI and patch applicability review pending; no independent DLL substitution |
| FFmpeg/libav | bundled actual library versions pending inventory | FFmpeg 9.1, 2026-11-20 | https://ffmpeg.org/download.html | Do not assume bundled avdec_h264 uses latest standalone FFmpeg; verify ABI/codec and Windows 10 compatibility |
| Python | CI runner actual version pending inventory | 3.15.2 as listed at official Windows release page | https://www.python.org/downloads/windows/ | CI tools separate from deployed recorder; compatible version review pending |
| PowerShell | deployed source baseline 5.1; CI pwsh actual pending | LTS 7.6.6 per Microsoft lifecycle page | https://learn.microsoft.com/powershell/scripting/install/powershell-support-lifecycle | Windows PowerShell 5.1 and pwsh 7 are separate compatibility targets |
| Node.js | runner actual pending | 26.14.0 LTS (2026-11-30) | https://nodejs.org/ja/blog/release/v26.14.0 | CI only, compatibility pending |
| .NET | actual target/runtime inventory pending | 11.0.0 STS / 10.0.15 LTS | https://dotnet.microsoft.com/en-us/platform/support/policy | Windows 10 target compatibility pending |
| OpenSSL | bundled actual version/use pending | 4.1.1 / 3.5.10 LTS (2026-12-01) | https://openssl-library.org/source/ | ABI and support branch check; do not mix major versions |
| zlib | frozen z-1.dll hash known, runtime version pending | 1.4 (2026-11-04) | https://www.zlib.net/ | MSVC library filename changes; no direct DLL substitution |
| x264, AAC, intl, MSVC, Actions and remaining transitive dependencies | actual version inventory incomplete | Not yet verified | official upstream sources to identify | OPEN, do not claim latest |

The official 1.28.8 and 1.28.9 videorate.c blobs both d0c1dcfa5a904d568d4063c1f893aa2b2541a2e0 (previous live source check). 1.28.9 includes RTP security follow-up and RTSP/depay fixes; replay may still differ due to other modules. Stock jobs download official installer plus vendor SHA256 sidecar and compare, record hashes of SDK bin DLLs and selected actual plugin paths/versions. Sidecar fetched from same official host, not independently pinned or signature verified. Existing frozen reference not overwritten. Stock comparison only, no patched GLib/GIO, no host, no full recorder/CPU/memory/ABI qualification. On any changed golden result inspect evidence; no automatic adoption. Future: daily official version check and dependency registry, full isolated patched candidate regression, explicit adoption decision.
