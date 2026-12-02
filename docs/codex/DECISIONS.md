# 設計判断・依存関係台帳 v1.1
Snapshot 2026-12-03 JST. Refer to EVIDENCE for verified values. Historical detailed records remain authoritative for their specific experiment. Status distinction: existing requirement, CI candidate, proposal, rejected as root solution.

| ID | Decision and reason | Status / source |
|---|---|---|
| D01 | avdec_h264 priority: existing CPU stability requirement | preserve SPEC |
| D02 | GLib/GIO same-build repair; do not force-close handles or periodic restart | isolated improvement E1; exact final combination/ABI pending |
| D03 | retain native strict common reference mapping instead of receiver PTS alone; independent source clock validation | CI candidate; docs/SYNC_ARCHITECTURE_COMPARISON.md and E3 |
| D04 | do not independently zero tracks: loses true initial phase | design constraint |
| D05 | retain audio output headroom64/256KiB rather than alter x264 medium or zerolatency | E5 ~89.94% comparative cutoff improvement; production candidate |
| D06 | AAC encoder priming distinct from mux rollover; no unconditional per-file trim | E6; correction qualification pending |
| D07 | preserve valid frames at EOS even when compositor shorter-side coverage ends; report invalid/repeated rows | E7; no blanket trim/repeat |
| D08 | separate bounded admission from accepted startup transfer; commit clock only with successful admission | existing CI architecture |
| D09 | one session stop latch across generations; transport recovery only after valid seal | CI gates; full production integration pending |
| D10 | independent track progress and bounded backoff; no artificial production duration/count cap | common policy candidate; actual continuous controller pending |
| D11 | separate diagnostic observer and recorder release; 72h/7d reporting | owner policy, separate release conditions |
| D12 | classify micro residual, do not postpone safe limited release indefinitely; no zero-leak assertion | agreed policy; G6/G9 still required |
| D13 | no wholesale rewrite or mass CI; reuse previous evidence and preserve history | owner policy |
| D14 | Codex trial before migration decision, use cloud only; no safety-check bypass | current owner direction |
| D15 | suggested model GPT-6.2 Sol Medium Standard; Astra escalation only when engineering evidence justifies | recommendation, actual consumption unmeasured |

## Dependencies and provenance
- Windows10 target, GitHub-hosted Windows CI (check each workflow image; not equivalent to host Win10).
- GStreamer MSVC x86_64 1.28.8 reference: docs/CORE_GIO_SDK_1288_REFERENCE.json contains six stock DLL SHA256 and candidate fingerprint; install_approved=false. Exact file blob63ccbe4ff858c9929e6850e230c0ea8ee32bb52f.
- GLib/GIO2.82.4 candidates from frozen branch: inspect docs/CORE_GIO_CANDIDATE_SAFETY_GATE.md and exact patch/build artifacts before selecting package; distinct stock/core/cache/combined variants and denominators, do not mix binaries. Historical candidate hash is not final approval.
- Preserve GStreamer plugins rtspsrc, avdec_h264 preference, compositor/videorate, x264enc, high-quality AAC encoder selection, splitmuxsink/mp4mux. Actual plugin/runtime resolution must be verified, not assume all present. ffprobe when existing namer uses it; no new dependency without need.
- Existing PowerShell launcher/GUI/namer/settings and observer wrappers; review actual interfaces, preserve DPAPI. Linux cloud Git/Python3/compiler for targeted unit tests, Windows CI for MSVC/runtime. No local recorder SDK changes.
- Release manifest must contain exact code SHA, compiler/build info, SDK hash, selected DLL hashes, ABI/API comparison, executable/observer identities, artifacts/inner vs outer SHA256 and install authorization. Current final manifest NOT_RUN. No claim all dependency assets backed up.
