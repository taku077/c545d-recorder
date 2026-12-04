# T07 candidate — fault-media disposition independent of split boundary

Status: proposed, CI-only. Not release approval or changed acceptance criteria.

## Evidence
- Phase7 (4 s accelerated split): a playable second video fragment can have zero AAC samples after the last admitted audio ends. Four prior runs show the pattern.
- Phase8 (3600 s setting, short fault trial, not real hourly rollover): one fragment has both streams but the decoded video extends 3.745–4.2853125 s beyond the decoded audio end across four runs. The previous stream-inventory PASS is not a normal recording quality PASS.
- Phase9 is a separate admitted-ID diagnostic. Prior readbacks support preservation of synthetic IDs, not bit-exact PCM, pixels, physical sync or ordinary A/V quality. The new live file audit is pending.

## Candidate disposition
Keep closed files with their original bytes and identities in private per-generation staging. Report actual per-track observed coverage, fault reason, generation, fragment ID, and verification state separately. Do not equate stream presence, EOS success, hash stability or a closed message with normal A/V qualification. Never synthesize audio or truncate already admitted video just to satisfy a stream-inventory gate. Distinguish:
1. qualified normal output (existing normal A/V checks, unchanged);
2. fault-associated closed output with observed partial coverage or empty post-admission audio (candidate for separately marked preservation, not normal output);
3. unqualified/incomplete or contradictory evidence (retain privately; no automatic publication or retry).
Do not assume all files in a fault epoch are degraded; independently assess each interval. Do not assume earlier files are normal from stream presence alone.

## Comparison and acceptance
Compare accelerated boundary crossing and the ordinary 3600s split setting using the same evidence dimensions: admission IDs/time ranges, decoded per-track time coverage, file identity, close/EOS/drain, prior-file protection and no fabricated media. Compare any prospective earlier cutoff or split policy against the existing admitted-data preservation baseline; if it loses previously admitted real media, reject it absent a separately approved requirement. A split command alone cannot restore absent source audio. GStreamer splitmuxsink splits at keyframe boundaries, and split-at-running-time can race advancing buffers. Do not introduce blocking probes or normal split changes simply to hide a fault-tail classification.

Next: inspect exact running live audit; then test phase7 and phase8 with independent admission and decoded interval evidence in the same runs. Require explicit owner approval before changing any fault-file disposition visible in production. No normal A/V relaxation, no new restart policy, no host change.

Reference: https://gstreamer.freedesktop.org/documentation/multifile/splitmuxsink.html

## 2026-12-04 bounded implementation

Normal 1.28.9 packet/continuous AAC attribution is complete for the short synthetic control; independent MP4 PCM differs, so strict normal qualification is unchanged. Implement a separate `fault-media.rejected-evidence.json` for completed decode/readback cases that fail existing aggregate adjacency/split-count/stage gates. It is diagnostic only, records all gate reasons, measured per-track boundaries, file hashes and observed coverage, and must never substitute for the existing private candidate manifest. Exclusive creation and digest readback protect existing files; no media edit, publication, or production fault policy. Earlier aborts before complete decode still fail closed without a complete report. Temporary CI files are removed by the existing harness; no durable host-storage claim. Existing guarded workflow runs once for this material new diagnostic path; no repeat if there is no new evidence. Production disposition remains unapproved.

## 2026-12-04 actual bounded fault comparison and decision

At test SHA 1e001ffff86ff348578399b052dae1f0dbbde36a, guarded [47197180776](https://github.com/taku077/c545d-recorder/actions/runs/47197180776) and baseline [47197180946](https://github.com/taku077/c545d-recorder/actions/runs/47197180946) completed FAIL. The new rejected-evidence record was successfully written and verified in real synthetic recording phases7/9 while retaining FAIL; existing phase8 candidate manifest reopened. Guarded total video-only coverage per phase7/8/9 was 0.573333333/0.474666667/0.573333333s vs baseline 4.189333333/4.117333333/4.320000000s. Guarded phases7/9 empty audio last3 frames (200ms) vs baseline47/48 frames (3.133/3.200s); these are separate runs, not identical admitted input. All guarded464 and baseline227 admitted audio identity markers matched, not exact waveform proof. No durable host retention test.

Recommendation for next product review: preserve original closed bytes, explicitly distinguish fault-associated partial coverage from qualified normal output and unqualified/unknown files. Preserve the existing user save-directory contract; any user-visible name/status/sidecar and recovery policy require separate review. Do not discard the three frames merely to pass inventory, and do not manufacture missing source audio. Aggregate adjacency remains a strict gate, not an assertion of actual per-track loss. No release, changed acceptance, or automatic publication authority. Stop repeating the already discriminated tests; production disposition awaits explicit owner policy approval. Independent P3 baseline preparation may use existing data without new integrated runs.
