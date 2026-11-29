"""Summarize numeric PCM traces from one hosted synthetic recording."""
import os
from pathlib import Path
import re
import sys

STAGES=("pcma_out","resample_in","resample_out","aac_in")
ROW=re.compile(r"C545D_AUDIO_TRACE,stage=([a-z_]+),running_ns=(\d+),pts_ns=(\d+),rate=(\d+),samples=(\d+),above=(\d+),first=(\d+),last=(\d+)")
NS=1_000_000_000
def require(ok):
    if not ok: raise ValueError("PCM trace contract")
def analyze(lines):
    records={k:[] for k in STAGES}
    for line in lines:
        line=line.strip()
        if not line.startswith("C545D_AUDIO_TRACE,"):continue
        m=ROW.fullmatch(line)
        require(m is not None and m[1] in records)
        t,pts,rate,n,above,first,last=map(int,m.groups()[1:])
        require(0<=t<=30*NS and rate in (8000,48000) and 0<n<=rate//10)
        require((above==0 and first==last==n) or (0<above<=n and 0<=first<=last<n and above<=last-first+1))
        records[m[1]].append((t,pts,rate,n,above,first,last))
    require(sum(map(len,records.values()))<8000)
    out={}
    for stage,rows in records.items():
        require(100<=len(rows)<=2000 and all(a[0]<=b[0] for a,b in zip(rows,rows[1:])))
        require(len({r[2] for r in rows})==1)
        onsets=[];last_active=None
        for t,pts,rate,n,above,first,last in rows:
            if above:
                start=t+first*NS//rate;end=t+last*NS//rate
                if last_active is None or start-last_active>150_000_000:
                    onsets.append(start)
                last_active=max(end,last_active if last_active is not None else end)
        require(len(onsets)==3)
        out[stage]=(len(rows),rows[0][2],onsets)
    return out
def main():
    if (os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))!=("true","Windows","github-hosted"):raise ValueError("Hosted only")
    stage,log=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    root=Path(os.environ["RUNNER_TEMP"]).resolve(strict=True)
    require(stage.parent==root and re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name))
    require((stage/".c545d-ci-owned").read_text().strip()=="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" and log.parent==stage and log.name=="record.stdout" and log.stat().st_size<=4_000_000)
    text=log.read_text(encoding="utf-8-sig",errors="replace")
    marker="GStreamer launching (EOS enabled); attempt="
    require(text.count(marker)==1)
    out=analyze(text.split(marker,1)[1].splitlines())
    for stage,(n,rate,times) in out.items():
        print(f"C545D_AUDIO_STAGE_GROUP,stage={stage},buffers={n},rate={rate},markers=3")
        for i,t in enumerate(times):
            print(f"C545D_AUDIO_STAGE_MARKER,stage={stage},index={i},running_ns={t}")
    print("C545D_AUDIO_STAGE_CAPTURE,stages=4,markers=12,qualification_not_implied=1")
def selftest():
    lines=[]
    for stage in STAGES:
        for j in range(550):
            rate=8000 if stage in ("pcma_out","resample_in") else 48000
            n=rate//25
            on=any(k<=j<k+6 for k in (50,125,225))
            lines.append(f"C545D_AUDIO_TRACE,stage={stage},running_ns={j*40000000},pts_ns={j*40000000},rate={rate},samples={n},above={n if on else 0},first={0 if on else n},last={n-1 if on else n}")
    out=analyze(lines)
    require(all(x[2]==[2*NS,5*NS,9*NS] for x in out.values()))
    for bad in (lines[:550],lines[:50]+[lines[50].replace("above=320","above=321")]+lines[51:],lines[:50]+[lines[50].replace("running_ns=2000000000","running_ns=0")]+lines[51:]):
        try:analyze(bad)
        except ValueError:continue
        raise RuntimeError("bad fixture accepted")
    print("C545D_AUDIO_TRACE_SELFTEST_PASS,positive=1,negative=3")
if __name__=="__main__":
    try:
        if sys.argv[1:]==["--selftest"]:selftest()
        else:main()
    except Exception:
        print("C545D_AUDIO_STAGE_FAIL")
        sys.exit(3)
