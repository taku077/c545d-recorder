"""Synthetic-only audio reference audit. Exact packet identity, PTS and sample fingerprint."""
import os,re,sys
from pathlib import Path
from check_c545d_jitter_stage_trace_ci import rows,unique,req,key,NONE

def correlate(raw,pay,rs,flush,min_join=500):
    req(len(flush)==1 and flush[0]["rows"]==len(rs) and flush[0]["dropped"]==0 and 0<len(rs)<=8192,"flush")
    req(all(r["stage"] in (2,3,4,5) and r["valid"] in (0,1) and r["ntp_count"] in (0,1)
        and (not r["valid"] or r["ntp_count"]==1) and (r["valid"] or r["relative_ns"]==0)
        and r["samples"]>0 and r["pts"]!=NONE for r in rs),"schema")
    req(min_join<=len(pay)<=550 and len({p["ssrc"] for p in pay})==1 and all(p["track"]==2 for p in pay),"pay")
    raw=unique(raw,lambda r:r["running"]);pp=unique(pay,key)
    pts=unique(pay,lambda p:p["running"])
    packets=unique([r for r in rs if r["stage"]==2],key)
    req(all(k in packets for k in pp),"packet_coverage")
    depay=unique([r for r in rs if r["stage"]==3],lambda r:r["pts"])
    decoded=unique([r for r in rs if r["stage"]==4],lambda r:r["pts"])
    resample=[r for r in rs if r["stage"]==5]
    joined={}
    time_hits=depay_hits=decode_hits=count_hits=signature_hits=0
    for t,src in raw.items():
        p=pts.get(t)
        if p is None:continue
        time_hits+=1
        a=packets[key(p)]
        b=depay.get(a["pts"]);d=decoded.get(a["pts"])
        depay_hits+=b is not None;decode_hits+=d is not None
        if b is None or d is None:continue
        if not(a["samples"]==b["samples"]==d["samples"]==320):continue
        count_hits+=1
        if not(a["signature"]==b["signature"]==d["signature"]):continue
        signature_hits+=1
        joined[t]=(src,a,b,d)
    print(f"C545D_AREF_JOIN,raw={len(raw)},pay={len(pay)},packets={len(packets)},depay={len(depay)},decoded={len(decoded)},time_hits={time_hits},depay_hits={depay_hits},decode_hits={decode_hits},count_hits={count_hits},signature_hits={signature_hits}")
    req(len(joined)>=min_join and len({v[1]["pts"] for v in joined.values()})==len(joined),"join")
    lost=gained=changed=peak=0;both=[]
    for t,(src,a,b,d) in sorted(joined.items()):
        lost+=a["valid"] and not(b["valid"] and d["valid"])
        gained+=not a["valid"] and (b["valid"] or d["valid"])
        if a["valid"] and b["valid"] and d["valid"]:
            delta=max(abs(b["relative_ns"]-a["relative_ns"]),abs(d["relative_ns"]-a["relative_ns"]))
            changed+=delta!=0;peak=max(peak,delta);both.append((src,d))
    referr=ptserr=0
    if both:
        s0,d0=both[0]
        for src,d in both:
            dt=src["offset_ns"]-s0["offset_ns"]
            referr=max(referr,abs(d["relative_ns"]-d0["relative_ns"]-dt))
            ptserr=max(ptserr,abs(d["pts"]-d0["pts"]-dt))
    print(f"C545D_AREF_TRACK,joined={len(joined)},both={len(both)},lost={lost},gained={gained},changed={changed},propagation_peak_ns={peak},ref_interval_peak_ns={referr},pts_interval_peak_ns={ptserr}")
    for m in range(3):
        keys=[t for t,r in raw.items() if r["marker"]==m]
        req(keys and min(keys) in joined,"marker")
        src,a,b,d=joined[min(keys)]
        print(f"C545D_AREF_MARKER,index={m},valid={d['valid']},source_offset_ns={src['offset_ns']}")
    req(resample and decoded,"resample")
    req(all(a["pts"]<b["pts"] for a,b in zip(resample,resample[1:])),"resample_pts")
    total=sum(r["samples"] for r in resample);expected=sum(r["samples"] for r in decoded.values())*6
    last_valid=max((i for i,r in enumerate(resample) if r["valid"]),default=-1)
    missing_inner=sum(not r["valid"] for r in resample[next((i for i,r in enumerate(resample) if r["valid"]),len(resample)):last_valid+1])
    tail=resample[last_valid+1:] if last_valid>=0 else []
    print(f"C545D_AREF_RESAMPLE,rows={len(resample)},samples={total},expected={expected},delta={total-expected},missing_inner={missing_inner},tail_rows={len(tail)},tail_samples={sum(r['samples'] for r in tail)},last_samples={resample[-1]['samples']},last_valid={resample[-1]['valid']}")
    print("C545D_AREF_PASS,qualification_not_implied=1")

def audit(s,r):
    raw=rows(s,"C545D_AUDIO_SOURCE_RAW",("marker","offset_ns","running"))
    pay=rows(s,"C545D_AUDIO_SOURCE_PAY",("track","ssrc","seq","rtp","running","pts"))
    flush=rows(s,"C545D_AUDIO_SOURCE_FLUSH",("raw","pay","overflow"))
    req(len(flush)==1 and flush[0]==dict(raw=len(raw),pay=len(pay),overflow=0) and len(pay)==550,"source_flush")
    print(f"C545D_AREF_SOURCE_FLUSH,raw={len(raw)},pay={len(pay)},overflow=0")
    correlate(raw,pay,
        rows(r,"C545D_AREF_ROW",("stage","samples","ssrc","seq","rtp","pts","ntp_count","valid","relative_ns","signature")),
        rows(r,"C545D_AREF_FLUSH",("rows","dropped")))

def selftest():
    import copy,contextlib,io
    raw=[];pay=[];rs=[]
    for i in range(3):
        t=i*40000000
        raw.append(dict(marker=i,offset_ns=t,running=t))
        pay.append(dict(track=2,ssrc=9,seq=i,rtp=i*320,running=t,pts=t))
        for stage in (2,3,4,5):
            rs.append(dict(stage=stage,samples=1920 if stage==5 else 320,ssrc=9 if stage==2 else 0,seq=i if stage==2 else 0,rtp=i*320 if stage==2 else 0,pts=t,ntp_count=1,valid=1,relative_ns=t,signature=i+1 if stage!=5 else 0))
    args=(raw,pay,rs,[dict(rows=len(rs),dropped=0)])
    def run(a):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            correlate(*a,min_join=3)
        return out.getvalue()
    req("both=3,lost=0,gained=0,changed=0" in run(args) and "delta=0" in run(args),"fixture")
    a=copy.deepcopy(args);a[2][-1].update(valid=0,ntp_count=0,relative_ns=0)
    req("tail_rows=1,tail_samples=1920" in run(a),"fixture_tail")
    for mode in range(5):
        a=copy.deepcopy(args)
        if mode==0:a[3][0]["dropped"]=1
        if mode==1:a[2][0]["ntp_count"]=2
        if mode==2:a[2][1]["signature"]=99
        if mode==3:a[2][6]["pts"]=0
        if mode==4:a[2][0]["seq"]=99
        try:run(a)
        except ValueError:continue
        raise ValueError("fixture_negative")
    print("C545D_AREF_SELFTEST,positive=2,negative=5")

def main():
    if sys.argv[1:]==["--selftest"]:return selftest()
    req((os.environ.get("GITHUB_ACTIONS"),os.environ.get("RUNNER_OS"),os.environ.get("RUNNER_ENVIRONMENT"))==("true","Windows","github-hosted"),"host")
    stage,s,r=(Path(x).resolve(strict=True) for x in sys.argv[1:])
    req(stage.parent==Path(os.environ["RUNNER_TEMP"]).resolve(strict=True) and re.fullmatch(r"c545d-ci-production-mirror-[a-f0-9]{32}",stage.name),"stage")
    req((stage/".c545d-ci-owned").read_text().strip()=="CI_MIRROR_ONLY_NOT_FOR_EXECUTION" and s==stage/"server.stdout" and r==stage/"record.stdout","ownership")
    req(s.stat().st_size<=2_000_000 and r.stat().st_size<=4_000_000,"file_size")
    data=r.read_text(encoding="utf-8-sig",errors="replace");marker="GStreamer launching (EOS enabled); attempt="
    req(data.count(marker)==1,"launch")
    audit(s.read_text(encoding="utf-8-sig",errors="replace"),data.split(marker,1)[1])
if __name__=="__main__":
    try:main()
    except ValueError as e:
        reason=str(e)
        print("C545D_AREF_FAIL,reason="+(reason if re.fullmatch(r"[a-z_]+",reason) else "invalid"))
        sys.exit(3)
    except Exception:
        print("C545D_AREF_FAIL,reason=unexpected")
        sys.exit(3)
