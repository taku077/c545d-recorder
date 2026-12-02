"""CI-only audit of source barcodes and same-process source probe times.
Invalid/unpaired and missing IDs are visible, not silently scored as sync.
No raw video, clock correction or physical exposure-time guarantee."""
import collections
import pathlib
import re
import sys

def read(path):
    return pathlib.Path(path).read_text(encoding="utf-8-sig").splitlines()

def audit(seconds, source, parts):
    goal=seconds*15
    truth=[{},{}]
    for line in source:
        if line.startswith("C545D_ROLLING_SOURCE_ID_FAIL"):raise ValueError("source marker failure")
        m=re.fullmatch(r"C545D_ROLLING_SOURCE_ID,track=([01]),id=(\d+),probe_ns=(\d+),pts_ns=(\d+)",line)
        if m:
            t,i,ns,pts=map(int,m.groups())
            if i!=len(truth[t]) or i>=65536 or (i and ns<=truth[t][i-1]):raise ValueError("source ID order")
            truth[t][i]=ns
    if any(len(x)<goal for x in truth):raise ValueError("source coverage")
    seen=[collections.Counter(),collections.Counter()]
    invalid=[[],[]];last=[-1,-1];reverse=[0,0]
    paired=outside=maxskew=total=0
    for part in parts:
        n=0
        for line in part:
            m=re.fullmatch(r"C545D_ROLLING_MP4_ID,row=(\d+),pts_ns=(\d+),left=(-?\d+),right=(-?\d+)",line)
            if not m:continue
            row,pts,l,r=map(int,m.groups())
            if row!=n:raise ValueError("readback ID order")
            n+=1
            for t,i in enumerate((l,r)):
                if i==-1:invalid[t].append(total);continue
                if i not in truth[t]:raise ValueError("unrecognized source identity")
                reverse[t]+=int(i<last[t]);last[t]=i;seen[t][i]+=1
            if l>=0 and r>=0:
                err=abs(truth[0][l]-truth[1][r]);paired+=1;outside+=int(err>100_000_000);maxskew=max(maxskew,err)
            total+=1
        summaries=[x for x in part if x.startswith("C545D_ROLLING_MP4_READBACK,track=0,")]
        if len(summaries)!=1 or not n or f",rows={n}," not in summaries[0]:raise ValueError("part row census")
    for t in (0,1):
        missing=sum(i not in seen[t] for i in range(goal))
        extra=sum(i>=goal for i in seen[t])
        interior=sum(0<i<total-1 for i in invalid[t])
        print(f"C545D_ROLLING_ID_AUDIT,track={t},expected={goal},unique={len(seen[t])},missing_expected={missing},extra_unique={extra},repeats={sum(seen[t].values())-len(seen[t])},invalid={len(invalid[t])},invalid_interior={interior},reverse={reverse[t]},first={min(seen[t],default=-1)},last={max(seen[t],default=-1)},publication=0")
    print(f"C545D_ROLLING_ID_SYNC,rows={total},paired={paired},unpaired={total-paired},outside_100ms={outside},max_probe_skew_ns={maxskew},parts={len(parts)},physical_sync_proof=0,publication=0")
    # Identity/sync verdict separate from gross playable recording verdict.
    if not paired:raise ValueError("no paired evidence")
    good=all(set(x)==set(range(goal)) for x in seen) and not any(reverse) and not any(invalid) and not outside
    print(f"C545D_ROLLING_ID_VERDICT,complete_and_within_100ms={int(good)},diagnostic_only=1,publication=0")

if __name__=="__main__":audit(int(sys.argv[1]),read(sys.argv[2]),[read(x) for x in sys.argv[3:]])
