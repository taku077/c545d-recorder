"""Audit source-to-jitter SR evidence independently of final media qualification."""
import os,re,sys
from pathlib import Path
from collections import Counter
from check_c545d_jitter_stage_trace_ci import rows,req,NONE
def audit(source,receiver):
    pay=rows(source,"C545D_RTP_SOURCE_PAY",("track","ssrc","seq","rtp","running","pts"))
    wire=rows(receiver,"C545D_RTSP_SR_WIRE",("group","ssrc","rtp","ntp"))
    sync=rows(receiver,"C545D_RTSP_SR_SYNC",("group","valid","ssrc","rate","sr","ntp","base","base_ns","offset"))
    req(len(wire)+len(sync)<512,"row_limit")
    complete=True
    for track in (0,1):
        ids={p["ssrc"] for p in pay if p["track"]==track}
        req(len(ids)==1,"source_identity")
        id=next(iter(ids))
        w=[r for r in wire if r["ssrc"]==id]
        v=[r for r in sync if r["ssrc"]==id and r["valid"]==1]
        groups={r["group"] for r in w+v}
        req(len(groups)<=1,"group_identity")
        # SR NTP conversion: floor of the fractional 32-bit seconds.
        def ntp_ns(n):return n*1_000_000_000//(1<<32)
        matched=[];used=set()
        for r in v:
            hits=[i for i,q in enumerate(w) if q["rtp"]==r["sr"]%(1<<32) and abs(ntp_ns(q["ntp"])-r["ntp"])<=1]
            if len(hits)==1 and r["rate"]==90000 and r["base_ns"]!=NONE and r["base"]!=NONE and r["sr"]>=r["base"]:
                used.add(hits[0]);matched.append(r)
        invalid=sum(r["valid"]!=1 for r in sync if r["group"] in groups)
        ok=len(w)>=2 and len(used)>=2 and not invalid
        complete &= ok
        print(f"C545D_SR_COVERAGE,track={track},wire={len(w)},callbacks={len(v)},matched_reports={len(used)},invalid={invalid},complete={int(ok)}")
        if not matched:continue
        first=matched[0]
        def mapping(r):return r["ntp"]-r["base_ns"]-(r["sr"]-r["base"])*1_000_000_000//r["rate"]
        ref=mapping(first)
        for i,r in enumerate(matched):
            print(f"C545D_SR_MAPPING,track={track},index={i},base_ns={r['base_ns']},base_delta_ns={r['base_ns']-first['base_ns']},mapping_delta_ns={mapping(r)-ref},applied_offset_ns={r['offset']}")
    print(f"C545D_SR_DIAGNOSTIC,complete={int(complete)},media_qualification_implied=0,release_HOLD=1")
    return complete
def main():
    req((os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))==("true","Windows","github-hosted"),"host")
    stage,s,r=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    req(stage.parent==Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) and re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name),"stage")
    req((stage/".c545d-ci-owned").read_text().strip()=="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" and s==stage/"server.stdout" and r==stage/"record.stdout","ownership")
    req(s.stat().st_size<=2_000_000 and r.stat().st_size<=4_000_000,"file_size")
    data=r.read_text(encoding="utf-8-sig",errors="replace");marker="GStreamer launching (EOS enabled); attempt="
    req(data.count(marker)==1,"launch")
    return audit(s.read_text(encoding="utf-8-sig",errors="replace"),data.split(marker,1)[1])
def selftest():
    import contextlib,io
    s=[];r=[]
    for t in (0,1):
        id=t+1
        s.append(f"C545D_RTP_SOURCE_PAY,track={t},ssrc={id},seq=1,rtp=0,running=0,pts=0")
        for i in (0,1):
            rt=i*90000;n=(100+i)<<32
            r.extend([f"C545D_RTSP_SR_WIRE,group=j{t},ssrc={id},rtp={rt},ntp={n}",f"C545D_RTSP_SR_SYNC,group=j{t},valid=1,ssrc={id},rate=90000,sr={rt},ntp={(100+i)*1000000000},base=0,base_ns=100,offset=0"])
    with contextlib.redirect_stdout(io.StringIO()):
        req(audit("\n".join(s),"\n".join(r)),"positive")
        req(not audit("\n".join(s),"\n".join(r[:-1])),"missing")
    print("C545D_SR_SELFTEST_PASS,positive=1,negative=1")
if __name__=="__main__":
    try:
        if sys.argv[1:]==["--selftest"]:selftest()
        else:sys.exit(0 if main() else 3)
    except Exception:
        print("C545D_SR_DIAGNOSTIC_FAIL")
        sys.exit(3)
