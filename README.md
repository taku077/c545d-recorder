# C545D Recorder — public source and project handoff

**最新の入口 / START HERE:** [docs/HANDOFF_READ_FIRST.md](docs/HANDOFF_READ_FIRST.md) · [AGENTS.md](AGENTS.md) · [自動更新 ACTIVE_HANDOFF](docs/ACTIVE_HANDOFF.md)。

現行安定運用版と次期版は別ブランチです。下記2026-11-16の内容は歴史的なソース基準であり、最新製品・作業状況ではありません。開発・実機変更・公開の可否は最新引き継ぎに従ってください。

A Windows 10 x64, PowerShell 5.1 + GStreamer recorder for two RTSP feeds from Tapo C545D.

## Historical baseline (2026-11-16)
- Source: `C545D_新デコーダ版_簡単起動_2026-11-16.zip`
- Launch: double-click `C545D_Start.vbs`
- H.264 decoder: prefer `avdec_h264`, fallback when unavailable
- Output: 2560×720 / 15fps; x264 `medium`, quantizer 24; hourly MP4 segments
- Status: candidate only, **not** verified for unattended 24×365 operation.
- Priority 1: no CPU usage increase as recording time elapses.
- Priority 2: private memory must converge; prevent unbounded growth.
- Preserve two-stream synchronization, audio, stop/restart behavior and MP4 continuity.

## Privacy
This public repository is for source, CI and sanitized notes only.
**Never upload** camera IPs, usernames/passwords, local settings, DPAPI files,
raw recordings, WPR ETL files or unredacted logs (including to the private repo).
No actual network credentials are needed for CI.

## Historical roadmap (2026-11-16)
1. Establish an auditable source baseline.
2. Run source checks on public GitHub Actions using a Windows runner.
3. Fix and verify long-duration CPU and memory behavior.
4. Migrate UI/control to C# WinForms and build a Windows EXE.

The source code is user-owned material from the project; third-party dependencies
retain their own licenses. No project-wide license has yet been selected.

## Continue in another AI or conversation
Read [docs/HANDOFF_READ_FIRST.md](docs/HANDOFF_READ_FIRST.md) first. Check live branch/PR and CI, then follow the owner’s latest authorized scope. The historical `main/docs/HANDOFF_CURRENT.md` does not override live branch evidence. Do not resume a held development phase merely because the handoff is available.
