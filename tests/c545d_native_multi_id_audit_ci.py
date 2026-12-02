"""CI-only ordered multi-MP4 identity census; file-local PTS is not a global clock."""
import argparse
import collections
import json
import pathlib
import re

SOURCE = re.compile(r"C545D_FRAME_SOURCE,track=([01]),id=(\d+),marker=[0-4],offset_ns=(\d+),pts_ns=(\d+)")
ROW = re.compile(r"C545D_NATIVE_DECODE_ID,track=([01]),row=(\d+),id=(-?\d+),pts_ns=(\d+)")
MARK = re.compile(r"C545D_NATIVE_DECODE_MARK,track=([012]),found=([01]),ordinal=\d+,pts_ns=\d+,buffers=(\d+)")
TIMING = re.compile(r"C545D_NATIVE_DECODE_TIMING,track=([02]),buffers=(\d+),units=(\d+),first_ns=(\d+),last_ns=(\d+),end_ns=(\d+),gap_ns=(\d+),overlap_ns=(\d+),invalid_duration=(\d+)")
LIMIT = 66_666_667


def audit(source, parts, expected, *, single_fragment=False):
    count_ok = len(parts) == 1 if single_fragment else len(parts) >= 2
    if not count_ok or len(expected) != 2 or any(not 1 <= n <= 330 for n in expected):
        raise ValueError("invalid finite fixture fragment or admitted count")
    truth = [{}, {}]
    for line in source:
        if line.startswith(("C545D_SYNC_SOURCE_ERROR", "C545D_SYNC_SOURCE_ATTACH_FAIL")):
            raise ValueError("source fixture failure")
        if not line.startswith("C545D_FRAME_SOURCE,"):
            continue
        m = SOURCE.fullmatch(line)
        if not m:
            raise ValueError("source row format")
        t, barcode, stamp, _ = map(int, m.groups())
        i = barcode - 512*t
        d = truth[t]
        if not 0 <= i < 330 or (d and (i <= max(d) or stamp <= d[max(d)])):
            raise ValueError("source order or range")
        d[i] = stamp
    counts = [collections.Counter(), collections.Counter()]
    invalid = [0, 0]
    reverse = [0, 0]
    last = [None, None]
    records = []
    total = paired = outside = 0
    max_abs = None
    for index, lines in enumerate(parts):
        rows = [[], []]
        marks = {}
        timing = {}
        for line in lines:
            if line.startswith("C545D_NATIVE_DECODE_ID,"):
                m = ROW.fullmatch(line)
                if not m:
                    raise ValueError("decoded row format")
                t, row, i, pts = map(int, m.groups())
                if not -1 <= i < 330 or row != len(rows[t]) or (rows[t] and pts <= rows[t][-1][1]):
                    raise ValueError("decoded row order or range")
                rows[t].append((i, pts))
            elif line.startswith("C545D_NATIVE_DECODE_TIMING,"):
                m = TIMING.fullmatch(line)
                if not m:
                    raise ValueError("decoded timing format")
                t, n, units, first, last_pts, end, gap, overlap, bad = map(int, m.groups())
                if t in timing or not n or not units or first > last_pts or bad > n:
                    raise ValueError("decoded timing census")
                if not bad and end <= last_pts:
                    raise ValueError("decoded timing end")
                timing[t] = dict(buffers=n, units=units, first_ns=first, last_ns=last_pts,
                                 end_ns=end, gap_ns=gap, overlap_ns=overlap,
                                 invalid_duration=bad)
            elif line.startswith("C545D_NATIVE_DECODE_MARK,"):
                m = MARK.fullmatch(line)
                if not m:
                    raise ValueError("decoded summary format")
                t, found, n = map(int, m.groups())
                if t in marks or n == 0 or (index == 0 and found != 1):
                    raise ValueError("decoded summary coverage")
                marks[t] = n
        if set(marks) != {0, 1, 2} or len(rows[0]) != len(rows[1]) or any(marks[t] != len(rows[t]) for t in (0, 1)):
            raise ValueError("part census")
        rec = {"part": index, "rows": len(rows[0]), "first_pts_ns": rows[0][0][1],
               "last_pts_ns": rows[0][-1][1], "previous_ids": last.copy(), "edges": []}
        if timing:
            if set(timing) != {0, 2} or any(timing[t]["buffers"] != marks[t] for t in (0, 2)):
                raise ValueError("decoded timing coverage")
            if (timing[0]["units"] != len(rows[0]) or timing[0]["first_ns"] != rec["first_pts_ns"]
                    or timing[0]["last_ns"] != rec["last_pts_ns"]):
                raise ValueError("video timing census")
            rec["timing"] = timing
        else:
            rec["timing"] = None
        for t in (0, 1):
            ids = [i for i, _ in rows[t] if i >= 0]
            rec["edges"].append([ids[0], ids[-1]] if ids else None)
            invalid[t] += len(rows[t])-len(ids)
            for i in ids:
                reverse[t] += int(last[t] is not None and i < last[t])
                last[t] = i
                counts[t][i] += 1
        for (l, lp), (r, rp) in zip(*rows):
            if lp != rp:
                raise ValueError("composite PTS mismatch")
            total += 1
            if l in truth[0] and r in truth[1]:
                skew = abs(truth[1][r]-truth[0][l])
                paired += 1
                outside += int(skew > LIMIT)
                max_abs = skew if max_abs is None else max(skew, max_abs)
        records.append(rec)
    missing = [sorted(set(range(expected[t]))-set(counts[t])) for t in (0, 1)]
    extra = [sorted(set(counts[t])-set(range(expected[t]))) for t in (0, 1)]
    return dict(parts=records, expected=list(expected), unique=[len(c) for c in counts], missing=missing,
                extra=extra, repeats=[sum(c.values())-len(c) for c in counts], invalid=invalid,
                reverse=reverse, paired=paired, unpaired=total-paired, outside_one_frame=outside,
                max_abs_ns=max_abs, admitted_count_id_census_pass=int(not any(missing+extra+reverse)),
                source_evidence_complete=int(paired == total),
                decoded_timing_complete=int(all(r["timing"] is not None and
                    all(not x["invalid_duration"] for x in r["timing"].values()) for r in records)),
                global_mux_timeline_proof=0,
                audio_sync_proof=0, physical_sync_proof=0, publication=0)


def selftest():
    source = [f"C545D_FRAME_SOURCE,track={t},id={512*t+i},marker=4,offset_ns={i*LIMIT+t*10000000},pts_ns={i*LIMIT}"
              for t in (0, 1) for i in range(4)]
    def part(pairs, first=False):
        return [f"C545D_NATIVE_DECODE_ID,track={t},row={n},id={i},pts_ns={n*LIMIT}"
                for n,p in enumerate(pairs) for t,i in enumerate(p)] + [
                f"C545D_NATIVE_DECODE_MARK,track={t},found={int(first)},ordinal=0,pts_ns=0,buffers={len(pairs)}" for t in range(3)]
    a, b = part([(0,0),(1,1)],True), part([(2,2),(3,3)])
    v = audit(source,[a,b],[4,4])
    assert audit(source, [a], [2, 2], single_fragment=True)["admitted_count_id_census_pass"]
    assert v["admitted_count_id_census_pass"] and v["paired"] == 4 and v["max_abs_ns"] == 10000000
    assert v["parts"][1]["previous_ids"] == [1,1] and not v["global_mux_timeline_proof"]
    v = audit(source,[a,part([(1,2),(3,3),(-1,3)])],[4,4])
    assert v["missing"] == [[2],[]] and v["invalid"] == [1,0] and not v["admitted_count_id_census_pass"]
    v = audit(source,[a,part([(0,2),(2,3),(3,3)])],[4,4])
    assert v["reverse"] == [1,0] and not v["admitted_count_id_census_pass"]
    v = audit(source[:-1],[a,b],[4,4])
    assert v["admitted_count_id_census_pass"] and v["unpaired"] == 1 and not v["source_evidence_complete"]
    for bad in [[a],[part([(0,0)]),b],[a,b[:-1]],[a,part([(330,2)])],[a,["C545D_NATIVE_DECODE_ID,broken"]]]:
        try:
            audit(source,bad,[4,4])
        except ValueError:
            continue
        raise AssertionError("invalid fixture accepted")
    def timed(p):
        n = 2
        return p + [
            f"C545D_NATIVE_DECODE_TIMING,track=0,buffers={n},units={n},first_ns=0,last_ns={LIMIT},end_ns={2*LIMIT},gap_ns=0,overlap_ns=0,invalid_duration=0",
            f"C545D_NATIVE_DECODE_TIMING,track=2,buffers={n},units=6400,first_ns=0,last_ns={LIMIT},end_ns={2*LIMIT},gap_ns=0,overlap_ns=0,invalid_duration=0"]
    v = audit(source,[timed(a),timed(b)],[4,4])
    assert v["decoded_timing_complete"] == 1 and v["parts"][1]["timing"][2]["units"] == 6400
    assert not v["global_mux_timeline_proof"] and not v["audio_sync_proof"]
    assert not audit(source,[timed(a),b],[4,4])["decoded_timing_complete"]
    try:
        audit(source,[timed(a),timed(b)[:-1]],[4,4])
    except ValueError:
        pass
    else:
        raise AssertionError("incomplete timing census accepted")
    print("C545D_MULTI_ID_SELFTEST_PASS,positive=6,negative=6,publication=0")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("--single-fragment", action="store_true")
    p.add_argument("--expected",nargs=2,type=int)
    p.add_argument("logs",nargs="*")
    args = p.parse_args()
    if args.selftest:
        selftest()
        return
    count_ok = len(args.logs) == 2 if args.single_fragment else len(args.logs) >= 3
    if args.expected is None or not count_ok or len(set(map(lambda x: pathlib.Path(x).resolve(),args.logs))) != len(args.logs):
        p.error("source, distinct ordered readback logs matching the fragment mode, and --expected L R required")
    read = lambda x: pathlib.Path(x).read_text(encoding="utf-8-sig").splitlines()
    v = audit(read(args.logs[0]),[read(x) for x in args.logs[1:]],args.expected,single_fragment=args.single_fragment)
    print("C545D_MULTI_ID_AUDIT,"+json.dumps(v,separators=(",",":")))
    if not v["admitted_count_id_census_pass"]:
        raise SystemExit(3)


if __name__ == "__main__":
    main()
