"""CI-only supplemental identity evidence; no timing correction or release gate.
Consumes the existing synthetic source and MP4 readback logs. Does not alter
the running rolling CI or its established verdict.
"""
import argparse
import collections
import json
import pathlib
import re

SOURCE = re.compile(r"C545D_ROLLING_SOURCE_ID,track=([01]),id=(\d+),probe_ns=(\d+),pts_ns=(\d+)")
ROW = re.compile(r"C545D_ROLLING_MP4_ID,row=(\d+),pts_ns=(\d+),left=(-?\d+),right=(-?\d+)")
SUMMARY = re.compile(r"C545D_ROLLING_MP4_READBACK,track=0,rows=(\d+),.*")
LIMIT = 100_000_000
FRAME = 66_666_667

def audit(source, parts, window_ns=60_000_000_000):
    if window_ns <= 0:
        raise ValueError("window")
    truth = [{}, {}]
    for line in source:
        if line.startswith("C545D_ROLLING_SOURCE_ID_FAIL"):
            raise ValueError("source failure")
        if line.startswith("C545D_ROLLING_SOURCE_ID,"):
            m = SOURCE.fullmatch(line)
            if not m:
                raise ValueError("malformed source")
            t, i, probe, pts = map(int, m.groups())
            d = truth[t]
            if i != len(d) or i >= 65536 or (i and probe <= d[i-1][0]):
                raise ValueError("source order")
            d[i] = (probe, pts)
    if not all(truth):
        raise ValueError("source coverage")
    windows = collections.defaultdict(list)
    edges = []
    invalid_count = [0, 0]
    invalid_examples = []
    reverse = [0, 0]
    last = [None, None]
    seen = [collections.Counter(), collections.Counter()]
    total = paired = offset = 0
    for part_index, lines in enumerate(parts):
        rows = []
        summaries = []
        for line in lines:
            if line.startswith("C545D_ROLLING_MP4_ID,"):
                m = ROW.fullmatch(line)
                if not m:
                    raise ValueError("malformed row")
                row, pts, l, r = map(int, m.groups())
                if row != len(rows) or (rows and pts <= rows[-1][0]):
                    raise ValueError("readback order")
                rows.append((pts, l, r))
            elif line.startswith("C545D_ROLLING_MP4_READBACK,track=0,"):
                m = SUMMARY.fullmatch(line)
                if not m:
                    raise ValueError("malformed summary")
                summaries.append(int(m[1]))
        if not rows or summaries != [len(rows)]:
            raise ValueError("part census")
        first_pts = rows[0][0]
        edges.append({"part": part_index, "first": rows[0], "last": rows[-1],
                      "rows": len(rows), "previous_ids": last.copy()})
        for row, (pts, l, r) in enumerate(rows):
            for t, i in enumerate((l, r)):
                if i == -1:
                    invalid_count[t] += 1
                    if len(invalid_examples) < 32:
                        invalid_examples.append({"part": part_index, "row": row,
                            "track": t, "pts_ns": pts, "other_id": (r,l)[t],
                            "edge": row in (0,len(rows)-1)})
                    continue
                if i not in truth[t]:
                    raise ValueError("unrecognized ID")
                reverse[t] += int(last[t] is not None and i < last[t])
                last[t] = i
                seen[t][i] += 1
            if l >= 0 and r >= 0:
                # Sign is right source probe minus left, not exposure time.
                skew = truth[1][r][0] - truth[0][l][0]
                windows[(offset + pts-first_pts)//window_ns].append(skew)
                paired += 1
            total += 1
        # Concatenated part-local timeline, not proof of a gapless mux boundary.
        offset += rows[-1][0]-first_pts+FRAME
    if not paired:
        raise ValueError("no paired rows")
    stats = []
    for k, values in sorted(windows.items()):
        stats.append({"window": k, "pairs": len(values), "min_ns": min(values),
                      "max_ns": max(values), "mean_ns": sum(values)//len(values),
                      "outside_100ms": sum(abs(x)>LIMIT for x in values)})
    return {"rows": total, "paired": paired, "invalid": invalid_count,
            "invalid_examples": invalid_examples, "reverse": reverse,
            "repeats": [sum(d.values())-len(d) for d in seen],
            "edges": edges, "windows": stats, "physical_sync_proof": 0,
            "publication": 0}

def selftest():
    source = [f"C545D_ROLLING_SOURCE_ID,track={t},id={i},probe_ns={1000000000+i*FRAME+t*10000000},pts_ns={i*FRAME}"
              for t in range(2) for i in range(4)]
    def part(pairs):
        return [f"C545D_ROLLING_MP4_ID,row={i},pts_ns={i*FRAME},left={l},right={r}"
                for i,(l,r) in enumerate(pairs)] + [f"C545D_ROLLING_MP4_READBACK,track=0,rows={len(pairs)},samples=0"]
    v = audit(source, [part([(0,0),(1,1)]),part([(2,2),(3,3)])], FRAME*2)
    assert v["paired"] == 4 and v["invalid"] == [0,0]
    assert [w["mean_ns"] for w in v["windows"]] == [10000000,10000000]
    assert v["edges"][1]["previous_ids"] == [1,1]
    v = audit(source,[part([(0,-1),(1,1)]),part([(1,2),(3,3)])])
    assert v["invalid"] == [0,1] and v["repeats"] == [1,0]
    assert v["invalid_examples"][0]["edge"] and v["paired"] == 3
    v = audit(source,[part([(0,3),(2,0)])])
    assert v["reverse"] == [0,1] and v["windows"][0]["outside_100ms"] == 2
    for bad in [part([(0,99)]),part([(-1,-1)]),part([(0,0)])[:-1],
                ["C545D_ROLLING_MP4_ID,row=0,pts_ns=0,left=0,right=oops"]]:
        try:
            audit(source,[bad])
        except ValueError:
            pass
        else:
            raise AssertionError("negative fixture accepted")
    print("C545D_ROLLING_ID_DETAIL_SELFTEST_PASS,positive=3,negative=4,publication=0")

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--selftest",action="store_true")
    p.add_argument("logs",nargs="*")
    args = p.parse_args()
    if args.selftest:
        selftest()
    else:
        if len(args.logs)<2:
            p.error("source and at least one ordered MP4 readback log required")
        read = lambda x: pathlib.Path(x).read_text(encoding="utf-8-sig").splitlines()
        print(json.dumps(audit(read(args.logs[0]),[read(x) for x in args.logs[1:]]),
                         separators=(",",":")))

if __name__ == "__main__":
    main()
