"""Bounded CI-only trace summary; don't publish raw process logs or media."""
import os
from pathlib import Path
import re
import sys

ROW=re.compile(r"C545D_SYNC_TRACE,stage=(rate_in|rate_out|mix_in|mix_out),element=([A-Za-z0-9_-]+),pad=([A-Za-z0-9_-]+),pts_ns=(\d+),running_ns=(\d+),left=([012]),right=([012])")

def main():
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT"))!=("true","Windows","github-hosted"):
        raise RuntimeError("Hosted only")
    stage,log=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    if stage.parent!=root or not re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name):
        raise RuntimeError("Invalid stage")
    if (stage/".c545d-ci-owned").read_text().strip()!="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" or log.parent!=stage or log.name!="record.stdout" or log.stat().st_size>4000000:
        raise RuntimeError("Invalid input")
    text=log.read_text(encoding="utf-8-sig",errors="replace")
    marker="GStreamer launching (EOS enabled); attempt="
    if text.count(marker)!=1:
        raise RuntimeError("Recorder launch coverage")
    records={}
    for line in text.split(marker,1)[1].splitlines():
        m=ROW.fullmatch(line.strip())
        if m:
            stage,element,pad,pts,t,l,r=m.groups()
            records.setdefault((stage,element,pad),[]).append(tuple(map(int,(t,pts,l,r))))
    keys=sorted(records)
    for i,key in enumerate(keys):
        rows=records[key]
        print(f"C545D_SYNC_STAGE_GROUP,stage={key[0]},group={i},frames={len(rows)},markers=0",flush=True)
    if len(keys)!=7 or sum(map(len,records.values()))>=8000:
        raise RuntimeError("Trace stage coverage")
    rates=sorted({k[1] for k in keys if k[0]=="rate_out"})
    expected={(stage,name,pad) for name in rates for stage,pad in (("rate_in","sink"),("rate_out","src"))}
    expected|={("mix_in","mix","sink_0"),("mix_in","mix","sink_1"),("mix_out","mix","src")}
    if len(rates)!=2 or set(keys)!=expected:
        raise RuntimeError("Trace topology")
    ok=True;total=0
    for i,key in enumerate(keys):
        rows=records[key]
        if not 30<=len(rows)<=600 or any(a[0]>b[0] for a,b in zip(rows,rows[1:])):
            ok=False
        for ch in ([0,1] if key[0]=="mix_out" else [0]):
            onsets=[];active=False;previous=0
            for t,pts,l,r in rows:
                value=(l,r)[ch]
                if value not in (0,1):
                    ok=False
                if value==1 and not active:
                    onsets.append((t,pts,previous))
                active=value==1
                previous=t
            total+=1
            if len(onsets)!=3:
                ok=False
            print(f"C545D_SYNC_STAGE_GROUP,stage={key[0]},group={i},frames={len(rows)},markers={len(onsets)}",flush=True)
            for idx,(t,pts,prev) in enumerate(onsets[:3]):
                print(f"C545D_SYNC_STAGE_MARKER,stage={key[0]},group={i},channel={ch},index={idx},running_ns={t},pts_ns={pts},previous_ns={prev}",flush=True)
    # A downstream queue may drop frames. Require ordered subsequence match,
    # not just onset proximity, and refuse to assign sides if ambiguous.
    def matches(rate,side):
        seq=iter(records[("rate_out",rate,"src")])
        return all(any(x==y for x in seq) for y in records[("mix_in","mix","sink_"+str(side))])
    maps=[m for m in ((0,1),(1,0)) if all(matches(rate,side) for rate,side in zip(rates,m))]
    unique=len(maps)==1
    for i,name in enumerate(rates):
        side=maps[0][i] if unique else 2
        for key in (("rate_in",name,"sink"),("rate_out",name,"src")):
            print(f"C545D_SYNC_STAGE_MAP,group={keys.index(key)},side={side}",flush=True)
    if not ok or total!=8:
        raise RuntimeError("Marker or frame coverage")
    print(f"C545D_SYNC_STAGE_CAPTURE,points=7,marker_tracks=8,mapping_unique={int(unique)},qualification_not_implied=1",flush=True)

if __name__=="__main__":
    try:
        main()
    except Exception:
        print("C545D_SYNC_STAGE_FAIL",flush=True)
        sys.exit(3)
