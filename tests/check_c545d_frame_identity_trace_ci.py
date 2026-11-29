"""Hosted synthetic frame IDs distinguish frame selection and timestamp changes."""
import os,re,sys
from pathlib import Path
S=re.compile(r"C545D_FRAME_SOURCE,track=([01]),id=(\d+),marker=([0123]),offset_ns=(\d+),pts_ns=(\d+)")
R=re.compile(r"C545D_FRAME_RECEIVER,group=([A-Za-z0-9_-]+),id=(\d+),valid=([01]),bright=([01]),running_ns=(\d+),pts_ns=(\d+)")
def req(x):
    if not x:raise ValueError("frame trace contract")
def audit(source,receiver):
    src={};recv={};invalid=0;groups={}
    for line in source.splitlines():
        if not line.startswith("C545D_FRAME_SOURCE,"):continue
        m=S.fullmatch(line);req(m)
        track,id,marker,t,pts=map(int,m.groups())
        req(id//512==track and id not in src)
        src[id]=(track,marker,t,pts)
    for line in receiver.splitlines():
        if not line.startswith("C545D_FRAME_RECEIVER,"):continue
        m=R.fullmatch(line);req(m)
        group=m[1];id,valid,bright,t,pts=map(int,m.groups()[1:])
        if not valid:invalid+=1;continue
        req(id<1024 and id not in recv)
        track=id//512
        req(groups.setdefault(group,track)==track)
        recv[id]=(track,bright,t,pts)
    req(len(groups)==2 and set(groups.values())=={0,1} and invalid<=2)
    for track in (0,1):
        ss={i:v for i,v in src.items() if v[0]==track};rr={i:v for i,v in recv.items() if v[0]==track}
        matched=sorted(ss.keys()&rr.keys())
        req(250<=len(ss)<=330 and 250<=len(rr)<=330 and len(matched)>=250)
        req(all(ss[i][1]!=3 if rr[i][1] else ss[i][1]==3 for i in matched))
        print(f"C545D_FRAME_COVERAGE,track={track},source={len(ss)},receiver={len(rr)},matched={len(matched)},invalid={invalid}")
        first_src=None;first_rx=None
        for marker in range(3):
            expected=sorted(i for i,v in ss.items() if v[1]==marker)
            seen=[i for i in expected if i in rr]
            req(3<=len(expected)<=4 and len(seen)>=2)
            si,ri=expected[0],seen[0]
            if marker==0:first_src=si;first_rx=ri
            source_interval=ss[si][2]-ss[first_src][2]
            receiver_interval=rr[ri][2]-rr[first_rx][2]
            same_id_error=receiver_interval-(ss[ri][2]-ss[first_rx][2])
            print(f"C545D_FRAME_MATCH,track={track},marker={marker},source_id={si},receiver_id={ri},missing_first={int(si!=ri)},source_interval_ns={source_interval},receiver_interval_ns={receiver_interval},same_id_interval_error_ns={same_id_error}")
    print("C545D_FRAME_TRACE_PASS,tracks=2,markers=6,qualification_not_implied=1")
def main():
    req((os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))==("true","Windows","github-hosted"))
    stage,s,r=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    req(stage.parent==Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) and re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name))
    req((stage/".c545d-ci-owned").read_text().strip()=="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" and s==stage/"server.stdout" and r==stage/"record.stdout")
    req(s.stat().st_size<=2_000_000 and r.stat().st_size<=4_000_000)
    text=r.read_text(encoding="utf-8-sig",errors="replace")
    marker="GStreamer launching (EOS enabled); attempt="
    req(text.count(marker)==1)
    audit(s.read_text(encoding="utf-8-sig",errors="replace"),text.split(marker,1)[1])
if __name__=="__main__":
    try:main()
    except Exception:
        print("C545D_FRAME_TRACE_FAIL")
        sys.exit(3)
