"""Audit retained numeric TCP comparison markers without repeating recording.
Source/receiver raw frame logs are private and deleted; this audits summaries,
not independent raw-frame identity. A strict sync failure remains a failure."""
import re
import sys
from pathlib import Path
P=re.compile(r"^(?:[^\t\r\n]+\t[^\t\r\n]+\t)?(?:\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z )?(C545D_[A-Z_]+,.*)$")
ORDER=(1,0)
def require(ok,reason):
    if not ok:raise ValueError(reason)
def fields(row):
    out={}
    for field in row.split(",")[1:]:
        k,sep,v=field.partition("=")
        require(sep and k not in out and re.fullmatch(r"-?\d+",v),"numeric field")
        out[k]=int(v)
    return out
def add(d,k,v):
    require(k not in d,"duplicate marker")
    d[k]=v
def audit(log):
    arms=[];a=None;final=None
    for line in log.splitlines():
        m=P.fullmatch(line)
        if not m:continue
        row=m[1];tag=row.split(",",1)[0]
        if tag=="C545D_TCP_TIMESTAMP_ARM":
            d=fields(row)
            require(len(arms)<2 and d==dict(enabled=ORDER[len(arms)]),"arm order")
            a=dict(mode=d["enabled"],coverage={},matches={},source={},output={},pairs={},tags={})
            arms.append(a)
        elif tag=="C545D_TCP_TIMESTAMP_COMPARISON":
            require(final is None,"duplicate final")
            final=fields(row)
        elif tag in ("C545D_TCP_TIMESTAMP_MIRROR","C545D_TCP_TIMESTAMP_ARGV","C545D_FRAME_COVERAGE","C545D_FRAME_MATCH","C545D_FRAME_TRACE_PASS","C545D_AV_SOURCE_ABSOLUTE","C545D_SYNC_MARKER","C545D_RTSP_SYNC_PAIR","C545D_RTSP_SYNC_SUMMARY","C545D_TCP_TIMESTAMP_CAPTURE_PASS","C545D_TCP_TIMESTAMP_ARM_FAIL"):
            require(a is not None,"missing arm")
            d=fields(row)
            if "enabled" in d:require(d["enabled"]==a["mode"],"mode")
            if tag=="C545D_FRAME_COVERAGE":add(a["coverage"],d["track"],d)
            elif tag=="C545D_FRAME_MATCH":add(a["matches"],(d["track"],d["marker"]),d)
            elif tag=="C545D_AV_SOURCE_ABSOLUTE":add(a["source"],(d["track"],d["index"]),d["offset_ns"])
            elif tag=="C545D_SYNC_MARKER":
                for t,k in enumerate(("left_ns","right_ns","audio_ns")):add(a["output"],(t,d["index"]),d[k])
            elif tag=="C545D_RTSP_SYNC_PAIR":add(a["pairs"],(d["index"],d["a"],d["b"]),d)
            elif tag=="C545D_TCP_TIMESTAMP_ARGV" and tag in a["tags"]:
                require(a["tags"][tag]==d,"conflicting repeated argv")
            else:add(a["tags"],tag,d)
    require(len(arms)==2,"incomplete arms")
    results=[]
    for a in arms:
        mode=a["mode"];tags=a["tags"]
        require(tags.get("C545D_TCP_TIMESTAMP_MIRROR")==dict(enabled=mode,exact_expected=1,only_tcp_timestamp=1,ntp_sync=1,robust=0,real_tapo=0),"mirror")
        require(tags.get("C545D_TCP_TIMESTAMP_ARGV")==dict(enabled=mode,rtsp_sources=2,ntp_sync=2),"argv")
        require(tags.get("C545D_FRAME_TRACE_PASS")==dict(tracks=2,markers=6,qualification_not_implied=1),"frame capture")
        require(set(a["coverage"])=={0,1} and set(a["matches"])=={(t,i) for t in (0,1) for i in range(3)},"frame coverage")
        require(set(a["source"])==set(a["output"])=={(t,i) for t in range(3) for i in range(3)},"absolute coverage")
        require(set(a["pairs"])=={(i,x,y) for i in range(3) for x,y in ((0,1),(0,2),(1,2))},"pair coverage")
        errors=[];missing=0;unmatched=0
        for t,c in a["coverage"].items():
            require(250<=c["matched"]<=min(c["source"],c["receiver"])<=330 and 0<=c["invalid"]<=2,"counts")
            unmatched+=c["source"]-c["matched"]
            prev=None
            for i in range(3):
                d=a["matches"][t,i]
                require(d["source_id"]//512==d["receiver_id"]//512==t and d["receiver_id"]>=d["source_id"],"identity range")
                require(d["missing_first"]==int(d["source_id"]!=d["receiver_id"]),"missing flag")
                require(d["source_interval_ns"]==a["source"][t,i]-a["source"][t,0],"source interval")
                if prev is not None:require(d["source_id"]>prev["source_id"] and d["receiver_id"]>prev["receiver_id"] and d["receiver_interval_ns"]>prev["receiver_interval_ns"],"marker order")
                else:require(d["receiver_interval_ns"]==d["same_id_interval_error_ns"]==0,"origin")
                # When selected IDs agree at both endpoints, interval difference is independently checkable.
                if not d["missing_first"] and not a["matches"][t,0]["missing_first"]:
                    require(d["same_id_interval_error_ns"]==d["receiver_interval_ns"]-d["source_interval_ns"],"same-ID arithmetic")
                errors.append(d["same_id_interval_error_ns"]);missing+=d["missing_first"];prev=d
        summary=dict(source_max_ns=0,recorded_max_ns=0,added_max_ns=0,elapsed_error_max_ns=0,markers=9)
        for i in range(3):
            for t in range(3):
                delta=(a["output"][t,i]-a["output"][t,0])-(a["source"][t,i]-a["source"][t,0])
                summary["elapsed_error_max_ns"]=max(summary["elapsed_error_max_ns"],abs(delta))
            for x,y in ((0,1),(0,2),(1,2)):
                s=a["source"][y,i]-a["source"][x,i];r=a["output"][y,i]-a["output"][x,i]
                require(a["pairs"][i,x,y]==dict(index=i,a=x,b=y,source_ns=s,recorded_ns=r,added_ns=r-s),"pair arithmetic")
                for k,n in (("source",s),("recorded",r),("added",r-s)):summary[k+"_max_ns"]=max(summary[k+"_max_ns"],abs(n))
        require(tags.get("C545D_RTSP_SYNC_SUMMARY")==summary,"summary mismatch")
        qualified=int(summary["source_max_ns"]<=80_000_000 and max(summary[k] for k in ("recorded_max_ns","added_max_ns","elapsed_error_max_ns"))<=100_000_000)
        require(tags.get("C545D_TCP_TIMESTAMP_CAPTURE_PASS")==dict(enabled=mode,sync_qualified=qualified,trace=1,stock=1,real_tapo=0,release_HOLD=1),"capture incomplete")
        require("C545D_TCP_TIMESTAMP_ARM_FAIL" not in tags,"failed capture")
        results.append(dict(enabled=mode,max_same_id_error_ns=max(map(abs,errors)),missing_first=missing,unmatched_source=unmatched,strict_sync=qualified,**summary))
    fails=2-sum(r["strict_sync"] for r in results)
    require(final==dict(arms=2,strict_sync_failures=fails,long_term_drift_proven=0,release_HOLD=1),"final coverage")
    return results
def fixture():
    rows=[]
    def emit(tag,d):rows.append(tag+","+",".join(f"{k}={v}" for k,v in d.items()))
    for mode in ORDER:
        emit("C545D_TCP_TIMESTAMP_ARM",dict(enabled=mode))
        emit("C545D_TCP_TIMESTAMP_MIRROR",dict(enabled=mode,exact_expected=1,only_tcp_timestamp=1,ntp_sync=1,robust=0,real_tapo=0))
        emit("C545D_TCP_TIMESTAMP_ARGV",dict(enabled=mode,rtsp_sources=2,ntp_sync=2))
        emit("C545D_TCP_TIMESTAMP_ARGV",dict(enabled=mode,rtsp_sources=2,ntp_sync=2))
        for t in (0,1):
            emit("C545D_FRAME_COVERAGE",dict(track=t,source=329,receiver=330,matched=329,invalid=0))
            for i,offset in enumerate((0,3000000000,7000000000)):
                id=t*512+31+(0,45,105)[i];err=mode*i*10000000
                emit("C545D_FRAME_MATCH",dict(track=t,marker=i,source_id=id,receiver_id=id,missing_first=0,source_interval_ns=offset,receiver_interval_ns=offset+err,same_id_interval_error_ns=err))
        emit("C545D_FRAME_TRACE_PASS",dict(tracks=2,markers=6,qualification_not_implied=1))
        for i,t in enumerate((2000000000,5000000000,9000000000)):
            for track in range(3):emit("C545D_AV_SOURCE_ABSOLUTE",dict(robust=0,track=track,index=i,offset_ns=t))
            emit("C545D_SYNC_MARKER",dict(index=i,left_ns=t,right_ns=t,audio_ns=t))
            for x,y in ((0,1),(0,2),(1,2)):emit("C545D_RTSP_SYNC_PAIR",dict(index=i,a=x,b=y,source_ns=0,recorded_ns=0,added_ns=0))
        emit("C545D_RTSP_SYNC_SUMMARY",dict(source_max_ns=0,recorded_max_ns=0,added_max_ns=0,elapsed_error_max_ns=0,markers=9))
        emit("C545D_TCP_TIMESTAMP_CAPTURE_PASS",dict(enabled=mode,sync_qualified=1,trace=1,stock=1,real_tapo=0,release_HOLD=1))
    emit("C545D_TCP_TIMESTAMP_COMPARISON",dict(arms=2,strict_sync_failures=0,long_term_drift_proven=0,release_HOLD=1))
    return "\n".join("job\tstep\t2026-11-29T15:12:00.0000000Z "+r for r in rows)
def selftest():
    s=fixture();r=audit(s)
    require(r[0]["max_same_id_error_ns"]==20000000 and r[1]["max_same_id_error_ns"]==0,"positive")
    for bad in (s.replace("same_id_interval_error_ns=10000000","same_id_interval_error_ns=10000001",1),
                s.replace("matched=329","matched=330",1),
                s.replace("ntp_sync=2","ntp_sync=1",1),
                s.replace("elapsed_error_max_ns=0","elapsed_error_max_ns=1",1),
                s.replace("missing_first=0","missing_first=1",1)):
        try:audit(bad)
        except ValueError:continue
        raise RuntimeError("negative fixture accepted")
    print("C545D_TCP_OFFLINE_SELFTEST_PASS,positive=1,negative=5")
if __name__=="__main__":
    if sys.argv[1:]==["--selftest"]:selftest()
    elif len(sys.argv)==2:
        results=audit(Path(sys.argv[1]).read_text(encoding="utf-8-sig"))
        for r in results:print("C545D_TCP_OFFLINE_ARM,"+",".join(f"{k}={v}" for k,v in r.items()))
        for k in ("max_same_id_error_ns","added_max_ns","recorded_max_ns","elapsed_error_max_ns"):
            print(f"C545D_TCP_OFFLINE_DELTA,metric={k},disabled_minus_enabled={results[1][k]-results[0][k]}")
        print("C545D_TCP_OFFLINE_PASS,arms=2,absolute_elapsed_crosscheck=1,raw_frame_identity_independent=0,long_term_drift_proven=0,release_HOLD=1")
    else:sys.exit(2)
