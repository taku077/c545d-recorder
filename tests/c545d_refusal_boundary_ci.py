"""CI-only refusal boundary contract. No media/timestamp mutation."""
from fractions import Fraction

NS = 10**9


def require(ok, message):
    if not ok:
        raise ValueError(message)


def verify(timing, spans):
    """Validate exact track adjacency in worker epoch + decoded local PTS.

    The nominal duration describes the maximum track end, not the video
    reference cut. Check its floor/ceil representation at nanosecond
    precision, not a general tolerance. This is not physical clock proof.
    """
    require(2 <= len(timing) == len(spans) <= 4, "boundary census")
    previous = None
    result = []
    for i, (row, (offset, tracks)) in enumerate(zip(timing, spans)):
        require(row["id"] == i and row["offset_ns"] == offset and
                type(offset) is int and 0 <= offset < 30*NS and
                (offset == 0 if i == 0 else offset > spans[i-1][0]),
                "fragment identity/order")
        require(type(row["duration_ns"]) is int and
                0 < row["duration_ns"] <= 30*NS, "nominal duration")
        require(set(tracks) == {"video", "audio"}, "track inventory")
        ends = {}
        starts = {}
        for kind, limit in (("video", 330), ("audio", 2048)):
            intervals = tracks[kind]
            require(0 < len(intervals) <= limit, "missing/bounded track")
            end = None
            for start, stop in intervals:
                require(isinstance(start, Fraction) and isinstance(stop, Fraction)
                        and -1 <= start < stop <= 31, "decoded interval")
                require(end is None or start == end, "internal " + kind + " gap/overlap")
                end = stop
            starts[kind] = intervals[0][0] + Fraction(offset, NS)
            ends[kind] = end + Fraction(offset, NS)
        require(starts["video"] == Fraction(offset, NS), "video reference start")
        if previous is not None:
            old_offset, old_duration, old_ends = previous
            require(starts["video"] == old_ends["video"], "video boundary gap/overlap")
            require(starts["audio"] == old_ends["audio"], "audio boundary gap/overlap")
            extent = (max(old_ends.values()) - Fraction(old_offset, NS))*NS
            lo = extent.numerator // extent.denominator
            hi = -(-extent.numerator // extent.denominator)
            require(old_duration in (lo, hi), "unexplained nominal extent")
            require(row["adjacency_delta_ns"] == offset-old_offset-old_duration,
                    "nominal delta provenance")
            result.append(dict(previous=i-1, current=i,
                               nominal_delta_ns=row["adjacency_delta_ns"],
                               nominal_extent_floor_ns=lo, nominal_extent_ceil_ns=hi,
                               video_delta_ns=0, audio_delta_ns=0))
        else:
            require(row["adjacency_delta_ns"] == 0, "first nominal offset")
        previous = (offset, row["duration_ns"], ends)
    return result


def selftest():
    q = Fraction
    def frames(n, step, start=q(0)):
        return [(start+j*step, start+(j+1)*step) for j in range(n)]
    def fixture():
        spans = [(0, dict(video=frames(60, q(1,15)), audio=frames(188,q(1024,48000)))),
                 (4*NS, dict(video=frames(54,q(1,15)),
                             audio=frames(166,q(1024,48000),q(512,48000))))]
        timing = [dict(id=0,offset_ns=0,duration_ns=4010666666,adjacency_delta_ns=0),
                  dict(id=1,offset_ns=4*NS,duration_ns=3600000000,adjacency_delta_ns=-10666666)]
        return timing, spans
    t,s = fixture()
    assert verify(t,s)[0]["nominal_delta_ns"] == -10666666
    t[0]["duration_ns"] += 1
    t[1]["adjacency_delta_ns"] -= 1
    assert verify(t,s)[0]["nominal_delta_ns"] == -10666667
    t,s = fixture()
    s[0][1]["audio"] = frames(375,q(512,48000))
    s[1][1]["audio"] = frames(166,q(1024,48000))
    t[0]["duration_ns"] = 4*NS
    t[1]["adjacency_delta_ns"] = 0
    assert verify(t,s)[0]["nominal_delta_ns"] == 0
    for case in ("audio_gap","audio_overlap","video_gap","video_overlap",
                 "empty_audio","internal_gap","internal_overlap","wrong_duration",
                 "wrong_offset","wrong_id","wrong_delta","video_start"):
        t,s = fixture()
        if case in ("audio_gap","audio_overlap"):
            shift = q(1 if case=="audio_gap" else -1,48000)
            s[1][1]["audio"] = [(a+shift,b+shift) for a,b in s[1][1]["audio"]]
        elif case in ("video_gap","video_overlap"):
            a,b = s[0][1]["video"][-1]
            s[0][1]["video"][-1] = (a,b+q(-1 if case=="video_gap" else 1,15000))
        elif case=="empty_audio":
            s[1][1]["audio"] = []
        elif case in ("internal_gap","internal_overlap"):
            shift = q(1 if case=="internal_gap" else -1,48000)
            a,b = s[0][1]["audio"][1]
            s[0][1]["audio"][1] = (a+shift,b)
        elif case=="wrong_duration":
            t[0]["duration_ns"] += 2
            t[1]["adjacency_delta_ns"] -= 2
        elif case=="wrong_offset":
            t[1]["offset_ns"] += 1
            s[1] = (s[1][0]+1,s[1][1])
        elif case=="wrong_id":
            t[1]["id"] = 2
        elif case=="wrong_delta":
            t[1]["adjacency_delta_ns"] = 0
        elif case=="video_start":
            s[0][1]["video"] = [(a+q(1,15),b+q(1,15)) for a,b in s[0][1]["video"]]
        try:
            verify(t,s)
        except ValueError:
            continue
        raise AssertionError("invalid evidence accepted: " + case)
    print("C545D_REFUSAL_BOUNDARY_SELFTEST_PASS,positive=3,negative=12,publication=0")


if __name__ == "__main__":
    selftest()
