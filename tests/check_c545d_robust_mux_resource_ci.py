"""Matched ABBA 30s native resource census; not real RTSP or hourly qualification."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import uuid
from check_c545d_tcp_fragment_diagnostic_ci import diagnose, inspect_boxes

FIELDS=("index","ms","cpu100ns","write_bytes","write_ops","read_bytes","read_ops","private","working_set","handles")
PAT=re.compile("C545D_ROBUST_RESOURCE,"+",".join(k+r"=(\d+)" for k in FIELDS))

def parse(lines):
    points=[]
    for line in lines:
        if line.startswith("C545D_ROBUST_RESOURCE,"):
            m=PAT.fullmatch(line)
            if not m:
                raise ValueError("Malformed resource row")
            points.append(dict(zip(FIELDS,map(int,m.groups()))))
    if not 27<=len(points)<=54 or [p["index"] for p in points]!=list(range(len(points))):
        raise ValueError("Resource coverage")
    if lines.count(f"C545D_ROBUST_RESOURCE_END,samples={len(points)},rc=0")!=1:
        raise ValueError("Resource completion")
    for a,b in zip(points,points[1:]):
        if any(b[k]<a[k] for k in ("ms","cpu100ns","write_bytes","write_ops","read_bytes","read_ops")):
            raise ValueError("Nonmonotonic cumulative counter")
    first,last=points[0],points[-1]
    elapsed=last["ms"]-first["ms"]
    if not 28000<=elapsed<=55000 or any(p["private"]<=0 or p["working_set"]<=0 or p["handles"]<=0 for p in points):
        raise ValueError("Resource range")
    d={k:last[k]-first[k] for k in ("cpu100ns","write_bytes","write_ops","read_bytes","read_ops","private","working_set","handles")}
    d["elapsed_ms"]=elapsed
    for k in ("private","working_set","handles"):
        d[k+"_peak"]=max(p[k] for p in points[1:-1])
        d[k+"_baseline"]=first[k]
        d[k+"_peak_over_baseline"]=d[k+"_peak"]-first[k]
    return d

def selftest():
    rows=["C545D_ROBUST_RESOURCE,"+",".join(f"{k}={v}" for k,v in zip(FIELDS,(i,1000*i,i*100,i*1000,i*2,i*10,i,10000+i,20000+i,10))) for i in range(31)]
    rows.append("C545D_ROBUST_RESOURCE_END,samples=31,rc=0")
    result=parse(rows)
    if result["cpu100ns"]!=3000 or result["write_bytes"]!=30000 or result["private_peak_over_baseline"]!=29:
        raise RuntimeError("Resource fixture mismatch")
    bad=[rows[:-1],rows[:10]+rows[11:],rows[:10]+[rows[10].replace("cpu100ns=1000","cpu100ns=0")]+rows[11:],rows[:10]+[rows[10].replace("private=10010","private=0")]+rows[11:]]
    for case in bad:
        try:
            parse(case)
        except ValueError:
            continue
        raise RuntimeError("Invalid resource fixture accepted")
    print("C545D_ROBUST_RESOURCE_SELFTEST_PASS,positive=1,negative=4",flush=True)

def main():
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),
        os.environ.get("RUNNER_ENVIRONMENT"))!=("true","Windows","github-hosted"):
        raise RuntimeError("Hosted only")
    selftest()
    sdk,exe=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    results=[]
    for arm,robust in enumerate((0,1,1,0)):
        stage=root/("c545d-ci-production-mirror-"+uuid.uuid4().hex)
        stage.mkdir()
        try:
            (stage/".c545d-ci-owned").write_text("CI_MIRROR_ONLY_NOT_FOR_EXECUTION")
            out=stage/"private-output"
            out.mkdir()
            p=subprocess.run([str(exe),str(robust),"0","0"],cwd=out,capture_output=True,text=True,timeout=65)
            lines=p.stdout.splitlines()
            print(f"C545D_ROBUST_RESOURCE_ARM,arm={arm},robust={robust},rc={p.returncode}",flush=True)
            for row in lines:
                if row.startswith(("C545D_ROBUST_RESOURCE,","C545D_ROBUST_RESOURCE_END,","C545D_ROBUST_ACTIVE,","C545D_ROBUST_FINAL_ACTIVE,","C545D_ROBUST_RUN,")):
                    print(row,flush=True)
            if p.returncode or sum(x.startswith("C545D_ROBUST_ACTIVE,") for x in lines)!=1 or sum(x.startswith("C545D_ROBUST_FINAL_ACTIVE,same=1,") for x in lines)!=1:
                raise RuntimeError("Active mux/exit gate")
            if robust and ("C545D_ROBUST_ACTIVE,robust=1,split=0,actual_child=1,update_ns=1000000000,reserve_ns=3600000000000" not in lines or
                           "C545D_ROBUST_FINAL_ACTIVE,same=1,update_ns=1000000000" not in lines):
                raise RuntimeError("Robust config gate")
            if not robust and "C545D_ROBUST_ACTIVE,robust=0,split=0,actual_child=1,update_ns=18446744073709551615,reserve_ns=18446744073709551615" not in lines:
                raise RuntimeError("Baseline config gate")
            runs=[x for x in lines if x.startswith(f"C545D_ROBUST_RUN,robust={robust},fault=0,split=0,eos=1,injected=0,reserve_remaining_ns=")]
            if len(runs)!=1:
                raise RuntimeError("EOS gate")
            remaining=int(runs[0].rsplit("=",1)[1])
            if robust and not 0<remaining<2**64-1:
                raise RuntimeError("Reserve headroom unavailable")
            d=parse(lines)
            files=sorted(out.glob("*.mp4"))
            if len(files)!=1:
                raise RuntimeError("Unexpected early split")
            media=files[0]
            flags,counts=diagnose(sdk,stage,media,1)
            layout,boxes=inspect_boxes(media)
            v,a=counts["video"],counts["audio"]
            if not (layout and boxes[b"moov"]==1 and all(flags.values()) and v[:2]==a[:2]==(0,1) and 445<=v[2]<=450 and 1430000<=a[2]<=1450000):
                raise RuntimeError("Media coverage gate")
            d.update(video=v[2],audio=a[2],file_bytes=media.stat().st_size,reserve_remaining_ns=remaining)
            results.append(d)
            print("C545D_ROBUST_RESOURCE_SUMMARY,arm="+str(arm)+",robust="+str(robust)+","+",".join(f"{k}={v}" for k,v in d.items()),flush=True)
        finally:
            shutil.rmtree(stage)
    for k in results[0]:
        if k=="reserve_remaining_ns":
            continue
        ab,ba=results[1][k]-results[0][k],results[2][k]-results[3][k]
        print(f"C545D_ROBUST_RESOURCE_CONTRAST,metric={k},ab={ab},ba={ba},median_x2={ab+ba}",flush=True)
    print("C545D_ROBUST_RESOURCE_PASS,arms=4,order=ABBA,seconds=30,actual_rtsp=0,real_hourly_split=0,physical_io_proven=0,release_HOLD=1",flush=True)

if __name__=="__main__":
    main()
