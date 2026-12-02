"""CI-only short strict MP4 identity audit; no clock correction or release gate."""
import argparse
import collections
import json
import pathlib
import re

SOURCE = re.compile(r"C545D_FRAME_SOURCE,track=([01]),id=(\d+),marker=[0-4],offset_ns=(\d+),pts_ns=(\d+)")
DECODE = re.compile(r"C545D_NATIVE_DECODE_ID,track=([01]),row=(\d+),id=(-?\d+),pts_ns=(\d+)")
MARK = re.compile(r"C545D_NATIVE_DECODE_MARK,track=([01]),found=1,ordinal=\d+,pts_ns=\d+,buffers=(\d+)")
LIMIT = 66_666_667

def audit(source, decoded):
    truth = [{}, {}]
    rows = [[], []]
    census = [[], []]
    for line in source:
        if line.startswith(("C545D_SYNC_SOURCE_ERROR", "C545D_SYNC_SOURCE_ATTACH_FAIL")):
            raise ValueError("source fixture failure")
        if not line.startswith("C545D_FRAME_SOURCE,"):
            continue
        m = SOURCE.fullmatch(line)
        if not m:
            raise ValueError("malformed source row")
        track, barcode, stamp, _ = map(int, m.groups())
        identity = barcode - 512*track
        d = truth[track]
        if not 0 <= identity < 330 or identity in d:
            raise ValueError("source identity range or duplicate")
        if d and (identity <= max(d) or stamp <= d[max(d)]):
            raise ValueError("source order")
        d[identity] = stamp
    for line in decoded:
        if line.startswith("C545D_NATIVE_DECODE_ID,"):
            m = DECODE.fullmatch(line)
            if not m:
                raise ValueError("malformed decoded row")
            t, row, identity, stamp = map(int, m.groups())
            if not -1 <= identity < 330 or row != len(rows[t]):
                raise ValueError("decoded identity range or row order")
            if rows[t] and stamp <= rows[t][-1][1]:
                raise ValueError("decoded PTS order")
            rows[t].append((identity, stamp))
        elif line.startswith(("C545D_NATIVE_DECODE_MARK,track=0,", "C545D_NATIVE_DECODE_MARK,track=1,")):
            m = MARK.fullmatch(line)
            if not m:
                raise ValueError("marker census")
            t, n = map(int, m.groups())
            census[t].append(n)
    if not rows[0] or len(rows[0]) != len(rows[1]) or any(census[t] != [len(rows[t])] for t in (0, 1)):
        raise ValueError("decoded row census")
    skew = []
    for (l, lp), (r, rp) in zip(*rows):
        if lp != rp:
            raise ValueError("composite row PTS mismatch")
        if l in truth[0] and r in truth[1]:
            skew.append(truth[1][r] - truth[0][l])
    tracks = []
    for t in (0, 1):
        ids = [i for i, _ in rows[t] if i >= 0]
        counts = collections.Counter(ids)
        known = set(counts) & set(truth[t])
        missing_between = (set(range(min(ids), max(ids)+1)) - set(counts)) if ids else set()
        tracks.append(dict(track=t, rows=len(rows[t]), unique=len(counts),
                           invalid=len(rows[t])-len(ids), unknown_source=sum(i not in truth[t] for i in ids),
                           source_rows=len(truth[t]), known_unique=len(known),
                           missing_between_observed=len(missing_between),
                           repeats=len(ids)-len(counts),
                           reverse=sum(b<a for a,b in zip(ids,ids[1:]))))
    return dict(tracks=tracks, paired=len(skew), unpaired=len(rows[0])-len(skew),
                outside_one_frame=sum(abs(x)>LIMIT for x in skew),
                max_abs_ns=max(map(abs,skew),default=None),
                first_signed_ns=skew[0] if skew else None,
                last_signed_ns=skew[-1] if skew else None,
                evidence_complete=int(len(skew)==len(rows[0])),
                diagnostic_only=1, physical_sync_proof=0,
                source_tail_may_be_unflushed=1, publication=0)

def selftest():
    def src(t,i,ns):
        return f"C545D_FRAME_SOURCE,track={t},id={512*t+i},marker=4,offset_ns={ns},pts_ns={ns}"
    def dec(pairs):
        out=[]
        for n,(l,r) in enumerate(pairs):
            for t,i in enumerate((l,r)):
                out.append(f"C545D_NATIVE_DECODE_ID,track={t},row={n},id={i},pts_ns={n*LIMIT}")
        return out+[f"C545D_NATIVE_DECODE_MARK,track={t},found=1,ordinal=1,pts_ns=0,buffers={len(pairs)}" for t in (0,1)]
    source=[src(t,i,100_000_000+i*LIMIT+t*10_000_000) for t in (0,1) for i in range(4)]
    a=audit(source,dec([(0,0),(1,1),(2,2)]))
    assert a["paired"]==3 and a["max_abs_ns"]==10_000_000 and a["evidence_complete"]==1
    a=audit(source,dec([(-1,0),(1,2),(1,1),(3,3)]))
    assert a["unpaired"]==1 and a["outside_one_frame"]==1 and a["tracks"][0]["repeats"]==1 and a["tracks"][1]["reverse"]==1
    a=audit(source[:-1],dec([(3,3)]))
    assert a["paired"]==0 and a["max_abs_ns"] is None and a["tracks"][1]["unknown_source"]==1
    for s,d in [(source+[source[0]],dec([(0,0)])),(source,dec([(0,0)])[:-1]),(source,dec([(0,330)])),(source,["C545D_NATIVE_DECODE_ID,broken"])]:
        try:
            audit(s,d)
        except ValueError:
            continue
        raise AssertionError("invalid fixture accepted")
    print("C545D_STRICT_ID_AUDIT_SELFTEST_PASS,positive=3,negative=4,publication=0")

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--selftest",action="store_true")
    parser.add_argument("logs",nargs="*")
    args=parser.parse_args()
    if args.selftest:
        selftest()
    else:
        if len(args.logs)!=2:
            parser.error("source and decoder log required")
        read=lambda p:pathlib.Path(p).read_text(encoding="utf-8-sig").splitlines()
        print("C545D_STRICT_ID_AUDIT,"+json.dumps(audit(*map(read,args.logs)),separators=(",",":")))

if __name__=="__main__":
    main()
