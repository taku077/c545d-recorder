# Synchronization architecture comparison (CI only)

- Record.ps1 at main, frozen 2dc42121 and PR62 965f0f8a identical in connector-returned content. Stock path uses rtspsrc TCP, latency=750, drop-on-latency=true, ntp-sync=true, tcp-timestamp=true. Deployed release identity not certified (latest release API 404).
- Existing experimental rt_map maps decoded reference timestamps into a common epoch, assumes those references are valid. Compressed hold adds right-only provisional PTS recovery and strict raw metadata cadence. Stop case-specific repairs pending comparison.
- Candidate: source RTP ticks to independently qualified common RTCP SR clock; separate reconstruction from receiver PTS and output scheduling. RTP clocks are per SSRC, not intrinsically shared. Preserve physical offsets, never independently zero tracks.
- Stage A numerical comparison: identical synthetic inputs, independent known truth, integer arithmetic, bounded SR interpolation, no extrapolation. Receiver PTS and direct reference proxies are NOT actual recorder executions. Assumed +/-250ppm, 10s anchor span are fixture-only. Future SR lookahead, bounded buffering, clock uncertainty and biased SR rejection remain unresolved. Two plausible SR anchors do not prove common capture time.
- Stage B next: use existing exact stock marker harness and current experimental path with identical synthetic sources, clock, faults, SDK and output verifier. Preserve actual SR and AU/payload identities for replay. Compare end-to-end marker offsets, frame/audio continuity, start/reconnect, stalls, and resources. Distinguish missing evidence from failed timing and media loss.
- Stage C: implement streaming candidate only after evidence for validated clock domain, bounded buffering, missing-SR policy, clock uncertainty and AU identity. Maintain 500us synthetic accuracy, existing 500ms correction guard, production media settings and 3600s split. No host action or release. Physical sync requires actual camera evidence.

Sources: https://www.rfc-editor.org/rfc/rfc3550.html ; https://gstreamer.freedesktop.org/documentation/additional/design/synchronisation.html ; https://gstreamer.freedesktop.org/documentation/rtpmanager/rtpjitterbuffer.html

## Stage A actual numerical execution

```
C545D_SYNC_MODEL_COMPARE,seconds=30,model=receiver_pts_proxy,rows=1650,missing=0,backward=1,outside=1201,max_ns=68314311,synthetic=1,publication=0
C545D_SYNC_MODEL_COMPARE,seconds=30,model=reference_meta_proxy,rows=1650,missing=0,backward=0,outside=93,max_ns=4779000,synthetic=1,publication=0
C545D_SYNC_MODEL_COMPARE,seconds=30,model=rtcp_bracket,rows=1650,missing=0,backward=0,outside=0,max_ns=121235,synthetic=1,publication=0
C545D_SYNC_MODEL_COMPARE,seconds=600,model=receiver_pts_proxy,rows=33000,missing=0,backward=1,outside=23688,max_ns=79995333,synthetic=1,publication=0
C545D_SYNC_MODEL_COMPARE,seconds=600,model=reference_meta_proxy,rows=33000,missing=0,backward=0,outside=93,max_ns=4779000,synthetic=1,publication=0
C545D_SYNC_MODEL_COMPARE,seconds=600,model=rtcp_bracket,rows=33000,missing=0,backward=0,outside=0,max_ns=121235,synthetic=1,publication=0
C545D_SYNC_MODEL_SELFTEST_PASS,positive=1,rejected=11,actual_recorder_comparison=0,publication=0
```
