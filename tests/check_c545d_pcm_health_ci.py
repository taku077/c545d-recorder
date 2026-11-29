"""Bounded PCM trace health census; diagnostic only, never a qualification gate."""
import os,re,sys
from pathlib import Path
from collections import Counter
from check_c545d_audio_sync_trace_ci import ROW,STAGES,NS

def census(lines):
    groups={k:[] for k in STAGES}
    invalid=0
    for line in lines:
        line=line.strip()
        if not line.startswith("C545D_AUDIO_TRACE,"):continue
        m=ROW.fullmatch(line)
        if not m or m[1] not in groups:
            invalid+=1
            continue
        t,pts,rate,n,above,first,last=map(int,m.groups()[1:])
        if not (0<=t<=30*NS and rate in (8000,48000) and 0<n<=rate//10 and
                ((above==0 and first==last==n) or (0<above<=n and 0<=first<=last<n and above<=last-first+1))):
            invalid+=1
            continue
        groups[m[1]].append((t,pts,rate,n,above,first,last))
    if sum(map(len,groups.values()))+invalid>=8000:raise ValueError("row_limit")
    result={}
    for stage,rr in groups.items():
        counts=Counter(r[1] for r in rr)
        backwards=sum(b[0]<a[0] for a,b in zip(rr,rr[1:]))
        repeat=sum(b[0]==a[0] for a,b in zip(rr,rr[1:]))
        gaps=[b[0]-a[0]-a[3]*NS//a[2] for a,b in zip(rr,rr[1:])]
        rates=len({r[2] for r in rr})
        onsets=0;last_active=None
        for t,pts,rate,n,above,first,last in rr:
            if above:
                start=t+first*NS//rate;end=t+last*NS//rate
                if last_active is None or start-last_active>150_000_000:onsets+=1
                last_active=max(end,last_active if last_active is not None else end)
        result[stage]=dict(rows=len(rr),pts_keys=len(counts),duplicate_keys=sum(v>1 for v in counts.values()),max_repeat=max(counts.values(),default=0),running_backward=backwards,running_equal=repeat,gap_min_ns=min(gaps,default=0),gap_max_ns=max(gaps,default=0),rate_count=rates,samples=sum(r[3] for r in rr),markers=onsets)
    return invalid,result

def fixture(t,pts=None,on=False):
    return f"C545D_AUDIO_TRACE,stage=pcma_out,running_ns={t},pts_ns={t if pts is None else pts},rate=8000,samples=320,above={320 if on else 0},first={0 if on else 320},last={319 if on else 320}"

def selftest():
    invalid,r=census([fixture(i*40000000) for i in range(5)])
    assert invalid==0 and r["pcma_out"]==dict(rows=5,pts_keys=5,duplicate_keys=0,max_repeat=1,running_backward=0,running_equal=0,gap_min_ns=0,gap_max_ns=0,rate_count=1,samples=1600,markers=0)
    invalid,r=census([fixture(0),fixture(40000000),fixture(40000000),fixture(0)])
    a=r["pcma_out"]
    assert invalid==0 and a["duplicate_keys"]==2 and a["max_repeat"]==2 and a["running_backward"]==1 and a["running_equal"]==1 and a["gap_min_ns"]==-80000000
    invalid,r=census([fixture(0,10),fixture(40000000,10)])
    assert invalid==0 and r["pcma_out"]["duplicate_keys"]==1 and r["pcma_out"]["running_equal"]==0
    invalid,r=census([fixture(t,on=True) for t in (0,40000000,300000000,600000000)])
    assert invalid==0 and r["pcma_out"]["markers"]==3
    invalid,r=census([fixture(0).replace("samples=320","samples=999"),"C545D_AUDIO_TRACE,bad"])
    assert invalid==2 and r["pcma_out"]["rows"]==0
    try:census([fixture(0)]*8000)
    except ValueError:pass
    else:raise AssertionError("limit")
    print("C545D_PCM_HEALTH_SELFTEST_PASS,cases=6")

def main():
    if sys.argv[1:]==["--selftest"]:selftest();return
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))!=("true","Windows","github-hosted"):raise ValueError("host")
    stage,log=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    if stage.parent!=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) or not re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name):raise ValueError("stage")
    if (stage/".c545d-ci-owned").read_text().strip()!="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" or log!=stage/"record.stdout" or log.stat().st_size>4000000:raise ValueError("input")
    text=log.read_text(encoding="utf-8-sig",errors="replace")
    marker="GStreamer launching (EOS enabled); attempt="
    if text.count(marker)!=1:raise ValueError("launch")
    invalid,groups=census(text.split(marker,1)[1].splitlines())
    for stage,stats in groups.items():
        print("C545D_PCM_HEALTH,stage="+stage+","+",".join(f"{k}={v}" for k,v in stats.items()))
    print(f"C545D_PCM_HEALTH_SUMMARY,invalid={invalid},qualification_not_implied=1")

if __name__=="__main__":
    try:main()
    except Exception:
        print("C545D_PCM_HEALTH_FAIL")
        sys.exit(3)
