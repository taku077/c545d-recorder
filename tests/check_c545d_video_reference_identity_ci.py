"""CI-only frame identity correlation; no PTS or buffer mutation."""
import os,re,sys
from pathlib import Path
from check_c545d_jitter_stage_trace_ci import rows,unique,req,key,NONE

def stage_unique(rs, fn, stage):
    try:return unique(rs,fn)
    except ValueError:
        counts={}
        for r in rs:
            k=fn(r);counts[k]=counts.get(k,0)+1
        print(f"C545D_REF_ID_DUPLICATE,stage={stage},rows={len(rs)},keys={len(counts)},duplicate_keys={sum(n>1 for n in counts.values())},max_repeats={max(counts.values(),default=0)}")
        raise

def correlate(raw,pay,frames,rx,ids,flush,min_join=250):
    req(len(flush)==1 and flush[0]["rows"]==len(ids) and flush[0]["dropped"]==0 and 0<len(ids)<=2048,"flush")
    req(all(r["stage"] in (0,1) and r["valid"] in (0,1) and r["ntp_count"]>=0
        and (not r["valid"] or r["ntp_count"]==1) and (r["valid"] or r["relative_ns"]==0)
        and r["ntp_count"]<=1 for r in ids),"metadata")
    raw=stage_unique(raw,lambda r:r["id"],"source_raw")
    frames=stage_unique(frames,lambda r:r["id"],"source_frame")
    rx=stage_unique([r for r in rx if r["valid"]==1],lambda r:r["id"],"receiver_frame")
    req(set(raw)==set(frames),"source")
    packets=stage_unique([r for r in ids if r["stage"]==0],key,"rtp")
    decoded=stage_unique([r for r in ids if r["stage"]==1],lambda r:r["id"],"decoded")
    req(set(decoded)==set(rx) and all(decoded[i]["pts"]==rx[i]["pts_ns"] for i in rx),"decoded_identity")
    markers={}
    for track in (0,1):
        pp=[r for r in pay if r["track"]==track]
        req(min_join<=len(pp)<=330 and len({r["ssrc"] for r in pp})==1,"pay")
        unique(pp,key)
        req(all(key(r) in packets for r in pp),"packet_coverage")
        source=[r for r in frames.values() if r["track"]==track]
        joined={}
        for r in source:
            t=raw[r["id"]]["running"]
            hits=[v for v in pp if v["running"]!=NONE and abs(v["running"]-t)<=2]
            if len(hits)==1 and r["id"] in decoded:
                joined[r["id"]]=packets[key(hits[0])]
        req(len(joined)>=min_join and len({key(r) for r in joined.values()})==len(joined),"join")
        both=[];lost=0;gained=0;changed=0;peak=0
        for i,a in sorted(joined.items()):
            b=decoded[i]
            lost+=a["valid"] and not b["valid"]
            gained+=b["valid"] and not a["valid"]
            if a["valid"] and b["valid"]:
                delta=b["relative_ns"]-a["relative_ns"]
                changed+=delta!=0;peak=max(peak,abs(delta))
                both.append((i,a,b))
        referr=ptserr=0
        if both:
            i0,a0,b0=both[0]
            for i,a,b in both:
                expected=frames[i]["offset_ns"]-frames[i0]["offset_ns"]
                referr=max(referr,abs(b["relative_ns"]-b0["relative_ns"]-expected))
                req(b["pts"]!=NONE and b0["pts"]!=NONE,"pts")
                ptserr=max(ptserr,abs(b["pts"]-b0["pts"]-expected))
        print(f"C545D_REF_ID_TRACK,track={track},joined={len(joined)},both={len(both)},lost={lost},gained={gained},changed={changed},propagation_peak_ns={peak},ref_interval_peak_ns={referr},pts_interval_peak_ns={ptserr}")
        for m in range(3):
            candidates=sorted(r["id"] for r in source if r["marker"]==m)
            req(candidates and candidates[0] in joined,"marker")
            i=candidates[0];b=decoded[i]
            markers[track,m]=(frames[i]["offset_ns"],b)
    for m in range(3):
        sa,a=markers[0,m];sb,b=markers[1,m]
        valid=int(a["valid"] and b["valid"])
        src=sb-sa
        ref=b["relative_ns"]-a["relative_ns"] if valid else 0
        print(f"C545D_REF_ID_PAIR,index={m},valid={valid},source_ns={src},reference_ns={ref},added_ns={ref-src if valid else 0}")
    print("C545D_REF_ID_PASS,tracks=2,qualification_not_implied=1")

def audit(s,r):
    correlate(rows(s,"C545D_RTP_SOURCE_RAW",("track","id","running")),
        rows(s,"C545D_RTP_SOURCE_PAY",("track","ssrc","seq","rtp","running","pts")),
        rows(s,"C545D_FRAME_SOURCE",("track","id","marker","offset_ns","pts_ns")),
        rows(r,"C545D_FRAME_RECEIVER",("group","id","valid","bright","running_ns","pts_ns")),
        rows(r,"C545D_REF_ID_ROW",("stage","id","ssrc","seq","rtp","pts","ntp_count","valid","relative_ns")),
        rows(r,"C545D_REF_ID_FLUSH",("rows","dropped")))

def selftest():
    import copy,contextlib,io
    raw=[];pay=[];frames=[];rx=[];ids=[]
    for track in (0,1):
        for j in range(3):
            i=track*512+j;t=j*100000000;v=t+track*1000
            raw.append(dict(id=i,track=track,running=t))
            frames.append(dict(id=i,track=track,marker=j,offset_ns=v,pts_ns=t))
            pay.append(dict(track=track,ssrc=track+1,seq=j,rtp=j*9000,running=t,pts=t))
            rx.append(dict(id=i,valid=1,pts_ns=t))
            ids.extend([dict(stage=0,id=0,ssrc=track+1,seq=j,rtp=j*9000,pts=t,ntp_count=1,valid=1,relative_ns=v),
                        dict(stage=1,id=i,ssrc=0,seq=0,rtp=0,pts=t,ntp_count=1,valid=1,relative_ns=v)])
    flush=[dict(rows=len(ids),dropped=0)]
    def run(args):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            correlate(*args,min_join=3)
        return out.getvalue()
    args=(raw,pay,frames,rx,ids,flush)
    out=run(args);req(out.count("both=3,lost=0,gained=0,changed=0")==2 and out.count("added_ns=0")==3,"fixture")
    a=copy.deepcopy(args);a[4][1].update(valid=0,ntp_count=0,relative_ns=0)
    req("lost=1" in run(a),"fixture_loss")
    for mode in range(4):
        a=copy.deepcopy(args)
        if mode==0:a[5][0]["dropped"]=1
        if mode==1:a[4][0]["ntp_count"]=2
        if mode==2:a[4][1]["id"]=1
        if mode==3:a[4][0]["seq"]=99
        try:run(a)
        except ValueError:continue
        raise ValueError("fixture_negative")
    print("C545D_REF_ID_SELFTEST,positive=2,negative=4")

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
        print("C545D_REF_ID_FAIL,reason="+(reason if re.fullmatch(r"[a-z_]+",reason) else "invalid"))
        sys.exit(3)
    except Exception:
        print("C545D_REF_ID_FAIL,reason=unexpected")
        sys.exit(3)
