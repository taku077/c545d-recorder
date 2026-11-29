"""Offline audit of stock dual-RTSP ABBA captures; no recording or credentials."""
import re
import sys
from fractions import Fraction
from pathlib import Path

P=re.compile(r"^(?:[^\t\r\n]+\t[^\t\r\n]+\t)?(?:\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?Z )?(C545D_(?:DUAL_[A-Z_]+|RTSP_SYNC_PAIR|RTSP_SYNC_SUMMARY),.*)$")
POINT=("robust","index","ms","cpu100ns","private","ws","handles","write_bytes","write_ops","read_bytes","read_ops")
COUNTERS=("ms","cpu100ns","write_bytes","write_ops","read_bytes","read_ops")
ORDER=(0,1,1,0)
METRICS=("elapsed_ms","cpu100ns","private_delta","private_peak","handles_delta","handles_peak","write_bytes","write_ops","read_bytes","read_ops","frames","samples","bytes","source_max_ns","recorded_max_ns","added_max_ns","elapsed_error_max_ns")
def req(ok,reason):
    if not ok: raise ValueError(reason)
def fields(line):
    d={}
    for f in line.split(",")[1:]:
        k,sep,v=f.partition("=")
        req(sep and k not in d and re.fullmatch(r"-?\d+",v),"numeric marker")
        d[k]=int(v)
    return d
def read(log):
    arms=[]; current=None; deltas={}; capture=None
    for line in log.splitlines():
        m=P.fullmatch(line)
        if not m: continue
        row=m[1];tag=row.split(",",1)[0]
        if tag=="C545D_DUAL_COMPARE_ARM":
            d=fields(row);i=len(arms)
            req(i<4 and d=={"arm":i,"robust":ORDER[i]},"arm order")
            current={"mode":ORDER[i],"points":[],"pairs":{}}
            arms.append(current)
        elif tag=="C545D_DUAL_COMPARE_DELTA":
            metric,rest=row.split(",",2)[1:]
            req(metric.startswith("metric="),"metric marker")
            k=metric[7:]
            req(k in METRICS and k not in deltas,"contrast duplicate")
            deltas[k]=fields(tag+","+rest)
        elif tag=="C545D_DUAL_COMPARE_CAPTURE":
            req(capture is None,"duplicate capture");capture=fields(row)
        elif tag in ("C545D_DUAL_RESOURCE_POINT","C545D_DUAL_RESOURCE_SUMMARY","C545D_DUAL_ROBUST_MEDIA","C545D_DUAL_ROBUST_SYNC","C545D_DUAL_ROBUST_CAPTURE_PASS","C545D_DUAL_COMPARE_ARM_FAIL","C545D_RTSP_SYNC_PAIR"):
            req(current is not None,"missing arm")
            d=fields(row)
            if "robust" in d: req(d["robust"]==current["mode"],"mode mismatch")
            if tag=="C545D_DUAL_RESOURCE_POINT":
                req(tuple(d)==POINT and d["index"]==len(current["points"]),"point order")
                current["points"].append(d)
            elif tag=="C545D_RTSP_SYNC_PAIR":
                k=(d["index"],d["a"],d["b"])
                req(k not in current["pairs"] and d["added_ns"]==d["recorded_ns"]-d["source_ns"],"pair arithmetic")
                current["pairs"][k]=d
            else:
                req(tag not in current,"duplicate marker");current[tag]=d
    return arms,deltas,capture
def arm_result(a):
    p=a["points"]; mode=a["mode"]
    req(10<=len(p)<=31,"point count")
    for x in p:
        req(all(x[k]>=0 for k in COUNTERS) and min(x["private"],x["ws"],x["handles"])>0,"point range")
    for x,y in zip(p,p[1:]):
        req(y["ms"]>x["ms"] and all(y[k]>=x[k] for k in COUNTERS),"monotonic counters")
    f,l=p[0],p[-1];ms=l["ms"]-f["ms"]
    req(9000<=ms<=30000,"elapsed coverage")
    d={k:l[k]-f[k] for k in COUNTERS if k!="ms"}
    d.update(robust=mode,points=len(p),elapsed_ms=ms,private_delta=l["private"]-f["private"],private_peak=max(x["private"] for x in p),handles_delta=l["handles"]-f["handles"],handles_peak=max(x["handles"] for x in p))
    req(a.get("C545D_DUAL_RESOURCE_SUMMARY")==d,"resource summary mismatch")
    media=a.get("C545D_DUAL_ROBUST_MEDIA",{})
    req(320<=media.get("frames",0)<=350 and 1020000<=media.get("samples",0)<=1100000 and media.get("bytes",0)>0,"media coverage")
    s=a.get("C545D_DUAL_ROBUST_SYNC",{})
    pairs=a["pairs"]
    req(set(pairs)=={(i,j,k) for i in range(3) for j,k in ((0,1),(0,2),(1,2))},"sync pair coverage")
    for i in range(3):
        for k in ("source_ns","recorded_ns","added_ns"):
            req(pairs[i,0,1][k]+pairs[i,1,2][k]==pairs[i,0,2][k],"sync triangle")
    for k in ("source","recorded","added"):
        req(s.get(k+"_max_ns")==max(abs(x[k+"_ns"]) for x in pairs.values()),"sync maxima")
    req(s.get("markers")==9 and s.get("elapsed_error_max_ns",-1)>=0,"sync elapsed coverage")
    qualified=int(s["source_max_ns"]<=80000000 and max(s[k] for k in ("recorded_max_ns","added_max_ns","elapsed_error_max_ns"))<=100000000)
    req(s.get("qualified")==qualified,"sync qualification")
    req(a.get("C545D_DUAL_ROBUST_CAPTURE_PASS")==dict(robust=mode,sync_qualified=qualified,stock=1,real_tapo=0,real_hourly_split=0,owned_rollback=1),"capture marker")
    req("C545D_DUAL_COMPARE_ARM_FAIL" not in a,"failed arm")
    d.update(media);d.update(s)
    rate={"cpu_one_core_pct":Fraction(d["cpu100ns"],ms*100),
          "write_bytes_per_sec":Fraction(d["write_bytes"]*1000,ms),
          "write_ops_per_sec":Fraction(d["write_ops"]*1000,ms),
          "private_bytes_per_sec":Fraction(d["private_delta"]*1000,ms),
          "ws_delta":l["ws"]-f["ws"]}
    # Align a common time window in the later report using per-arm raw rates.
    # The absolute starting media times are not measured; no claim of alignment.
    return d,rate
def audit(log):
    arms,contrasts,capture=read(log)
    req(len(arms)==4,"incomplete ABBA")
    results=[arm_result(a) for a in arms];raw=[x[0] for x in results]
    rates=[x[1] for x in results]
    req(set(contrasts)==set(METRICS),"contrast coverage")
    for k in METRICS:
        req(contrasts[k]==dict(ab=raw[1][k]-raw[0][k],ba=raw[2][k]-raw[3][k]),"contrast arithmetic")
    fails=sum(1-x["qualified"] for x in raw)
    req(capture==dict(arms=4,strict_sync_failures=fails,actual_tapo=0,hourly_split_proven=0),"capture summary")
    return rates,fails
def report(rates,fails):
    for i,r in enumerate(rates):
        print("C545D_DUAL_OFFLINE_ARM,arm="+str(i)+","+",".join(f"{k}={float(v):.6f}" for k,v in r.items()))
    for k in rates[0]:
        a=rates[1][k]-rates[0][k];b=rates[2][k]-rates[3][k]
        print(f"C545D_DUAL_OFFLINE_DELTA,metric={k},ab={float(a):.6f},ba={float(b):.6f},median={float((a+b)/2):.6f}")
    print(f"C545D_DUAL_OFFLINE_AUDIT_PASS,arms=4,strict_sync_failures={fails},elapsed_error_independent=0,physical_io_proven=0,release_HOLD=1")
def fixture():
    lines=[];ds=[]
    def emit(tag,d):lines.append(tag+","+",".join(f"{k}={v}" for k,v in d.items()))
    for i,b in enumerate(ORDER):
        emit("C545D_DUAL_COMPARE_ARM",dict(arm=i,robust=b))
        p=[]
        for j in range(12):
            x=dict(zip(POINT,(b,j,1000*j,1000000*j,200000+j,100000+j,100,1000*j,2*j,100*j,j)))
            p.append(x);emit("C545D_DUAL_RESOURCE_POINT",x)
        d={k:p[-1][k]-p[0][k] for k in COUNTERS if k!="ms"}
        d.update(robust=b,points=12,elapsed_ms=11000,private_delta=11,private_peak=200011,handles_delta=0,handles_peak=100)
        emit("C545D_DUAL_RESOURCE_SUMMARY",d)
        media=dict(robust=b,frames=333,samples=1057024,bytes=80000+b*1000)
        emit("C545D_DUAL_ROBUST_MEDIA",media);d.update(media)
        for j in range(3):
            for x,y in ((0,1),(0,2),(1,2)):
                emit("C545D_RTSP_SYNC_PAIR",dict(index=j,a=x,b=y,source_ns=0,recorded_ns=0,added_ns=0))
        s=dict(robust=b,qualified=1,source_max_ns=0,recorded_max_ns=0,added_max_ns=0,elapsed_error_max_ns=0,markers=9)
        emit("C545D_DUAL_ROBUST_SYNC",s);d.update(s)
        emit("C545D_DUAL_ROBUST_CAPTURE_PASS",dict(robust=b,sync_qualified=1,stock=1,real_tapo=0,real_hourly_split=0,owned_rollback=1))
        ds.append(d)
    for k in METRICS:emit("C545D_DUAL_COMPARE_DELTA",dict(metric=k,ab=ds[1][k]-ds[0][k],ba=ds[2][k]-ds[3][k]))
    emit("C545D_DUAL_COMPARE_CAPTURE",dict(arms=4,strict_sync_failures=0,actual_tapo=0,hourly_split_proven=0))
    return "\n".join("job\tstep\t2026-11-29T14:18:00.0000000Z "+x for x in lines)
def selftest():
    s=fixture();r,f=audit(s);req(f==0 and r[0]["cpu_one_core_pct"]==10,"positive fixture")
    for bad in (s.replace("points=12","points=11",1),s.replace("added_ns=0","added_ns=1",1),s.replace("qualified=1","qualified=0",1),s.replace("metric=frames,ab=0","metric=frames,ab=1",1),s.replace("index=10,ms=10000","index=11,ms=10000",1)):
        try:audit(bad)
        except ValueError:continue
        raise RuntimeError("negative fixture accepted")
    print("C545D_DUAL_OFFLINE_SELFTEST_PASS,positive=1,negative=5")
if __name__=="__main__":
    if len(sys.argv)==2 and sys.argv[1]=="--selftest":selftest()
    elif len(sys.argv)==2:report(*audit(Path(sys.argv[1]).read_text(encoding="utf-8-sig")))
    else:sys.exit(2)
