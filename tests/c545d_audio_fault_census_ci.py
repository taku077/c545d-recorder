"""Offline synthetic fault evidence. Never a normal A/V or publication gate."""
import argparse
import json
from pathlib import Path


def census(admission, fragments):
    def uint(value):
        if type(value) is not int or value < 0:
            raise ValueError("invalid unsigned census field")
        return value

    startup = uint(admission["startup_samples_8k"])
    live = uint(admission["live_samples_8k"])
    last = uint(admission["last_mapped_pts_ns"])
    dur = uint(admission["last_duration_ns"])
    if uint(admission["invalid_size"]) or not live or not dur or last >= 2**64-1 or dur >= 2**64-1:
        raise ValueError("invalid or incomplete live audio admission evidence")
    if not fragments:
        raise ValueError("missing fragments")
    end = last + dur
    expected = (startup + live) * 6
    decoded = 0
    unknown = []
    empty = []
    before_end = []
    offset_prev = None
    for i, f in enumerate(fragments):
        if uint(f["id"]) != i:
            raise ValueError("missing, duplicate or unordered fragment id")
        offset = uint(f["offset_ns"])
        if (offset_prev is not None and offset <= offset_prev) or not uint(f["duration_ns"]):
            raise ValueError("invalid fragment timing")
        offset_prev = offset
        state = f["audio_state"]
        units = f["decoded_samples_48k"]
        if state == "unknown":
            if units is not None:
                raise ValueError("unknown readback must not imply zero")
            unknown.append(i)
        elif state == "empty":
            if uint(units) != 0:
                raise ValueError("empty audio with nonzero samples")
            empty.append(i)
            if offset < end:
                before_end.append(i)
        elif state == "decoded":
            if not uint(units):
                raise ValueError("decoded audio with zero samples")
            decoded += units
        else:
            raise ValueError("unknown audio state")
    delta = decoded - expected
    return dict(admitted_samples_8k=startup+live, expected_samples_48k=expected,
                observed_decoded_samples_48k=decoded, observed_delta_samples=delta,
                admitted_audio_end_ns=end, empty_fragments=empty,
                empty_before_admitted_audio_end=before_end, unknown_fragments=unknown,
                census_complete=int(not unknown),
                count_shortfall=int(not unknown and delta < 0),
                count_shortfall_known=int(not unknown),
                audio_identity_proof=0, physical_sync_proof=0,
                normal_av_pass=0, publication=0)


def selftest():
    # Values from synthetic Windows fault fixtures; no recorded media.
    def admission(start, live, end):
        return dict(startup_samples_8k=start, live_samples_8k=live,
                    invalid_size=0, last_mapped_pts_ns=end-40_000_000,
                    last_duration_ns=40_000_000)
    def part(i, offset, duration, state, units):
        return dict(id=i, offset_ns=offset, duration_ns=duration,
                    audio_state=state, decoded_samples_48k=units)
    a = admission(23040, 6080, 3648074978)
    f = [part(0, 0, 4_000_000_000, "decoded", 175744),
         part(1, 4_000_000_000, 3133333333, "empty", 0)]
    v = census(a, f)
    assert v["observed_delta_samples"] == 1024 and v["census_complete"] == 1
    assert v["empty_fragments"] == [1] and not v["empty_before_admitted_audio_end"]
    assert not v["audio_identity_proof"] and not v["normal_av_pass"]
    v = census(a, [f[0], dict(f[1], audio_state="unknown", decoded_samples_48k=None)])
    assert v["unknown_fragments"] == [1] and not v["census_complete"] and not v["count_shortfall_known"]
    v = census(a, [dict(f[0], decoded_samples_48k=174719), f[1]])
    assert v["count_shortfall"] and v["observed_delta_samples"] == -1
    v = census(admission(23040, 6080, 4_000_000_001), f)
    assert v["empty_before_admitted_audio_end"] == [1]
    v = census(admission(21440, 5760, 3407647878), [part(0, 0, 7466666666, "decoded", 164225)])
    assert v["observed_delta_samples"] == 1025 and not v["empty_fragments"]
    for bad in ([], [f[1]], [f[0], dict(f[1], offset_ns=0)],
                [f[0], dict(f[1], decoded_samples_48k=1)],
                [f[0], dict(f[1], audio_state="unknown")],
                [dict(f[0], decoded_samples_48k=0), f[1]]):
        try:
            census(a, bad)
        except ValueError:
            continue
        raise AssertionError("invalid census accepted")
    print("C545D_AUDIO_FAULT_CENSUS_SELFTEST_PASS,positive=5,negative=6,publication=0")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--selftest", action="store_true")
    p.add_argument("input", nargs="?", help="JSON with admission and ordered fragments; use unknown for unverified readback")
    args = p.parse_args()
    if args.selftest:
        selftest()
    elif args.input:
        data = json.loads(Path(args.input).read_text(encoding="utf-8-sig"))
        print("C545D_AUDIO_FAULT_CENSUS," + json.dumps(census(data["admission"], data["fragments"]), separators=(",", ":")))
    else:
        p.error("input or --selftest required")


if __name__ == "__main__":
    main()
